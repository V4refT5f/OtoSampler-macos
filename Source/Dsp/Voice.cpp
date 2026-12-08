// SPDX-License-Identifier: AGPL-3.0-only
#include "Voice.h"
#include "Interp.h"

namespace oto
{
namespace
{
inline double wrap1 (double v) noexcept { return v - std::floor (v + 0.5); }
}

void Voice::start (const SampleData& d, int midiNote, float vel, float glideFromPitch,
                   const VoiceParams& p, std::uint64_t serial) noexcept
{
    note_ = midiNote;
    serial_ = serial;
    velocity = (1.f - p.velSens) + p.velSens * std::clamp (vel, 0.f, 1.f);
    gated = true; active = true; pedalHeld = false; preview = false;
    detuneSemis = 0.f; uniGain = 1.f; follower = false;
    const int N = d.numSamples();
    // Start never goes beyond the loop start point while Sustain Loop is on
    const float startNorm = std::min (std::clamp (p.startNorm, 0.f, 1.f),
                                      maxStartNorm (d.source->map, N, p.loopOn, p.loopStartNorm, p.loopEndNorm));
    a = (double) startNorm * std::max (0, N - 1);
    glideOffset = (p.glideMs > 0.5f && glideFromPitch == glideFromPitch) ? glideFromPitch - (float) midiNote : 0.f;
    lfoPhase = 0.0; vibTime = 0.0; initDone = false; loopArmed = false; rPrev = 1.f;
    grainsReady = false;

    // the output fundamental starts in phase with the source, so that an unshifted note rebuilds the original waveform
    const auto& M = d.source->model;
    if (M.valid()) { const double t = M.thetaAt (a); theta = t - std::floor (t); }
    else theta = 0.0;

    adsr.setSampleRate (sr);
    adsr.setParams (p.attackMs, p.decayMs, p.sustain, p.releaseMs);
    adsr.kill();
    adsr.noteOn();
}

void Voice::evalAt (const AdditiveModel& M, const HarmonicChannel& hc, double pos, const EvalCfg& cfg,
                    const LoopInfo& L, float wn, PartialSet& out) noexcept
{
    if (wn > 0.f)
    {
        // Denoise: average with the previous / next pitch period (aperiodic parts cancel, the partials stay)
        const double T = 1.0 / std::max (1.0e-5, (double) M.f0At (pos));
        const double th = M.thetaAt (pos);
        const double pa = pos - T, pb = pos + T;
        evalPartials (M, hc, pos, cfg, scratch, tapC);
        evalPartials (M, hc, pa, cfg, scratch, tapA);
        evalPartials (M, hc, pb, cfg, scratch, tapB);
        averageSets (out, tapC, tapA, wrap1 (th - M.thetaAt (pa)), wn, tapB, wrap1 (th - M.thetaAt (pb)), wn);
    }
    else evalPartials (M, hc, pos, cfg, scratch, out);

    // loop cross-fade: blend with the same material one loop length earlier (phase aligned)
    if (L.active && pos >= L.e - L.xf)
    {
        const float w2 = crossW2 ((pos - (L.e - L.xf)) / L.xf);
        const double pos2 = pos - L.len;
        evalPartials (M, hc, pos2, cfg, scratch, tapA);
        blendSets (out, tapA, w2, wrap1 (M.thetaAt (pos) - M.thetaAt (pos2)));
    }
}

void Voice::render (const SampleData& d, const VoiceParams& p, float bendTarget,
                    float* outL, float* outR, int n) noexcept
{
    if (! active || d.numChannels() == 0) return;
    const int N = d.numSamples();
    if (N < 4) { kill(); return; }
    if (usesSampler (d)) { renderSampler (d, p, bendTarget, outL, outR, n); return; }
    if (! d.hasAdditive()) { kill(); return; }

    const AdditiveModel& M = d.source->model;
    const AdditiveData& D = *d.add;
    const int nch = (int) std::min<size_t> (2, D.ch.size());
    const double srcSr = d.source->sampleRate;
    const double k = srcSr / sr;

    adsr.setParams (p.attackMs, p.decayMs, p.sustain, p.releaseMs);
    const float normGain = p.normalize ? 0.89f / std::max (1e-6f, d.peak) : 1.f;
    const float targetGain = p.gain * normGain * velocity * uniGain;
    if (! initDone) { gainSm = targetGain; bendCur = bendTarget; initDone = true; }

    // ---- loop points (snapped to pitch marks => whole number of periods) ----
    // The loop stays active while the note is released, so the release tail fades out inside the loop
    // and the part of the sample after the loop is never played.
    LoopInfo L;
    {
        const auto lr = resolveLoop (d.source->map, N, p.loopStartNorm, p.loopEndNorm);
        if (lr.valid)
        {
            L.s = lr.s; L.e = lr.e; L.len = lr.e - lr.s;
            L.xf = std::max (1.0, std::min ((double) p.loopXfadeMs * 0.001 * srcSr, L.len * 0.5));
            L.active = p.loopOn;
        }
    }

    const float dn = std::clamp (p.denoise, 0.f, 1.f);   // applies in every mode
    const float wn = dn * (1.f / 3.f);
    const float residualGain = 1.f - dn;

    const float bendCoef = std::exp (-1.f / (0.005f * (float) sr));
    const float gainCoef = std::exp (-1.f / (0.010f * (float) sr));
    const float glideCoef = p.glideMs > 0.5f ? std::exp (-6.9f / (p.glideMs * 0.001f * (float) sr)) : 0.f;
    const double vibInc = (double) p.vibRate / sr;
    const float vibDepth = p.vibDepthCents * 0.01f;
    const double vibDelay = (double) p.vibDelayMs * 0.001 * sr, vibFade = 0.1 * sr;

    int done = 0;
    while (done < n && active)
    {
        const int want = std::min (kChunk, n - done);

        // ---- per-sample scalar parameters: pitch ratio, envelope, gain ----
        float amp[kChunk];
        double sumR = 0.0;
        int len = 0;
        bool ended = false;
        for (int i = 0; i < want; ++i)
        {
            bendCur = bendTarget + (bendCur - bendTarget) * bendCoef;
            gainSm  = targetGain + (gainSm - targetGain) * gainCoef;
            glideOffset *= glideCoef;
            if (std::abs (glideOffset) < 1e-4f) glideOffset = 0.f;

            float vib = 0.f;
            if (vibDepth > 0.f)
            {
                const double onset = std::clamp ((vibTime - vibDelay) / vibFade, 0.0, 1.0);
                vib = vibDepth * (float) onset * (float) std::sin (2.0 * kPi * lfoPhase);
                lfoPhase += vibInc; if (lfoPhase >= 1.0) lfoPhase -= std::floor (lfoPhase);
            }
            vibTime += 1.0;

            const float semis = (float) (note_ - p.rootKey) + p.coarseSemis + detuneSemis + bendCur + vib + glideOffset;
            const double r = std::exp2 ((double) std::clamp (semis, -72.f, 72.f) / 12.0);

            const float env = adsr.next();
            if (! adsr.isActive()) { ended = true; break; }
            amp[i] = env * gainSm;
            sumR += r;
            ++len;
        }
        if (len == 0) { active = false; break; }
        const double rAvg = sumR / (double) len;
        rPrev = (float) rAvg;

        // ---- read position ----
        if (L.active && ! loopArmed && a < L.e) loopArmed = true;
        const bool lp = L.active && loopArmed;
        if (! lp && a >= (double) N) { active = false; break; }
        LoopInfo Lc = L; Lc.active = lp;

        const double da = k * (p.speedHold ? (double) len : sumR);      // source samples covered by this block
        const double aEnd = a + da;
        const double step = da / (double) len;

        // ---- pitch: phase advance of the output fundamental ----
        // Exact phase increment of the source along the read path (no integration drift), scaled by the pitch ratio when
        // the read position does not follow the pitch (Speed Hold). Pitch Flatten blends towards the constant median
        // pitch: fully where the voice is clearly periodic, not at all where the harmonic model is unreliable (breath,
        // creak, consonants) or where the pitch is far from the median (a pitch tracking error would be amplified).
        const double dthSrc = M.thetaAt (aEnd) - M.thetaAt (a);
        const double dthNat = p.speedHold ? dthSrc * rAvg : dthSrc;     // the pitch the read path has by itself
        double dTheta = dthNat;
        double wFlat = 0.0;                                             // how far this block is flattened (0..1)
        if (p.flatten)
        {
            const double dthFlat = (double) M.refF0 * k * sumR;
            auto reach = [&] (double pos)                               // 1 up to 7 semitones from the median, 0 from 12
            {
                const double st = std::abs (12.0 * std::log2 (std::max (1.0e-6, (double) M.refF0) / std::max (1.0e-6, (double) M.f0At (pos))));
                return std::clamp ((12.0 - st) / 5.0, 0.0, 1.0);
            };
            const double wConf = std::min ({ (double) M.flatWAt (a), (double) M.flatWAt (0.5 * (a + aEnd)), (double) M.flatWAt (aEnd) });
            const double w = wConf * std::min (reach (a), reach (aEnd));
            // below 5% the block is not flattened at all (exact reproduction), above it the weight grows from 0
            wFlat = w > 0.05 ? (w - 0.05) / 0.95 : 0.0;
            if (wFlat > 0.0 && dthNat > 1.0e-9 && dthFlat > 1.0e-9) dTheta = std::exp ((1.0 - wFlat) * std::log (dthNat) + wFlat * std::log (dthFlat));

            // Where the pitch is not flattened the partials have to sit exactly where the source has them: the residual
            // (which holds whatever the partials do not) stays on the source time line, and partials that are out of step
            // with it stop cancelling its periodic part, which is heard as noise. After a flattened stretch the phase of the
            // output fundamental is therefore brought back to the source phase: at once where there are no partials
            // (unvoiced), otherwise gradually (at most 8% of the pitch advance per block).
            if (std::abs (rAvg - 1.0) < 1.0e-3 && wFlat < 1.0)
            {
                const double err = wrap1 (theta - M.thetaAt (a));
                if (std::abs (err) > 1.0e-6)
                {
                    if (! M.voicedAt (a) && ! M.voicedAt (aEnd)) theta = M.thetaAt (a) - std::floor (M.thetaAt (a));
                    else
                    {
                        const double maxStep = 0.08 * std::abs (dthNat);
                        dTheta -= std::clamp (0.25 * err, -maxStep, maxStep) * (1.0 - wFlat);
                    }
                }
            }
        }
        const double fOut = dTheta / (double) len;                      // cycles per output sample
        const int hNyq = (int) std::min (1000.0, std::floor (0.5 / std::max (1.0e-6, fOut)));

        // Output pitch / source pitch at both ends of the block. It is the pitch ratio of the note (rAvg) times the
        // flatten ratio of the position (wFlat sets how far that is applied: the same blend as dTheta above). Without Pitch
        // Flatten it is exactly rAvg, so a ratio of 1 reads the envelope without any shift.
        auto flatRatioAt = [&] (double pos)
        {
            if (wFlat <= 0.0) return 1.0;
            return std::pow (std::max (1.0e-6, (double) M.refF0) / std::max (1.0e-6, (double) M.f0At (pos)), wFlat);
        };
        const double flatS = flatRatioAt (a), flatE = flatRatioAt (aEnd);
        const double rhoS0 = rAvg * flatS;
        const double rhoE0 = rAvg * flatE;

        // Pitch Flatten must never move the formants: the envelope is always read at the frequency that matches the
        // (flattened) pitch. Without Formant Hold only the transposition by the note / Pitch knob moves the formants,
        // so that part (the average pitch ratio of the block) is taken out of the ratio used to read the envelope.
        const double envDiv = p.formantHold ? 1.0 : std::max (1.0e-3, rAvg);
        const double rhoS = std::clamp (rhoS0 / envDiv, 1.0 / 64.0, 64.0);
        const double rhoE = std::clamp (rhoE0 / envDiv, 1.0 / 64.0, 64.0);

        // The envelope is read at shifted frequencies when the pitch is shifted against the source: by the note (Formant
        // Hold) or by Pitch Flatten. Otherwise the stored partials are played as they are, which is exact (the envelope
        // path interpolates phase shape and pulse position separately, which is not the same for voices whose pulse
        // position jumps, like creak). Pitch Flatten is not applied at all where the voice is not reliably periodic.
        const bool envPath = (p.formantHold && std::abs (rAvg - 1.0) > 1.0e-3) || wFlat > 0.0;

        EvalCfg cs, ce;
        cs.formantHold = ce.formantHold = envPath;
        int nOut;
        if (envPath)
        {
            cs.rho = (float) rhoS; ce.rho = (float) rhoE;
            cs.ampScale = std::sqrt (std::clamp (cs.rho, 0.25f, 4.f));   // keeps the level when fewer / more partials share the envelope
            ce.ampScale = std::sqrt (std::clamp (ce.rho, 0.25f, 4.f));
            nOut = std::min ({ kMaxOutPartials, hNyq, (int) ((double) M.stride / std::min (rhoS, rhoE)) });
        }
        else nOut = std::min ({ M.stride, hNyq });
        nOut = std::max (0, nOut);
        cs.n = ce.n = nOut;

        const double th0 = theta - std::floor (theta);
        float harm[2][kChunk];
        for (int c = 0; c < nch; ++c)
        {
            for (int i = 0; i < len; ++i) harm[c][i] = 0.f;
            if (nOut == 0) continue;
            const HarmonicChannel& hc = D.ch[(size_t) c];
            evalAt (M, hc, a, cs, Lc, wn, setA);
            evalAt (M, hc, aEnd, ce, Lc, wn, setB);

            for (int j = 0; j < nOut; ++j)
            {
                const double h = (double) (j + 1);
                const double fh = h * fOut;
                if (fh > 0.45)                                           // fade out towards Nyquist, no aliasing
                {
                    const float g = (float) std::clamp ((0.5 - fh) / 0.05, 0.0, 1.0);
                    setA.amp[j] *= g; setB.amp[j] *= g;
                }
                double ps = h * th0 + (double) setA.ph[j];
                ps -= std::floor (ps);
                pStart[j] = (float) ps;
                pInc[j] = (float) ((h * dTheta + (double) wrap1 ((double) setB.ph[j] - (double) setA.ph[j])) / (double) len);
            }
            float mx = 0.f;
            for (int j = 0; j < nOut; ++j) mx = std::max ({ mx, setA.amp[j], setB.amp[j] });
            bankAdd (setA.amp, setB.amp, pStart, pInc, nOut, len, harm[c], 1.0e-4f * mx);   // partials 80 dB below the strongest are skipped
        }

        // ---- residual (consonants, breath, anything the partials do not explain): read at the source speed ----
        const int nres = (int) std::min<size_t> (2, D.residual.size());
        for (int i = 0; i < len; ++i)
        {
            const double pos = a + step * (double) i;
            float res[2] = { 0.f, 0.f };
            for (int c = 0; c < nres; ++c)
            {
                const float* rd = D.residual[(size_t) c].data();
                float v = readSample (rd, N, pos);
                if (lp && pos >= L.e - L.xf)
                {
                    const float w2 = crossW2 ((pos - (L.e - L.xf)) / L.xf);
                    v = v * std::sqrt (1.f - w2) + readSample (rd, N, pos - L.len) * std::sqrt (w2);   // equal power for noise
                }
                res[c] = v * residualGain;
            }
            if (nres == 1) res[1] = res[0];
            float l = (nch > 0 ? harm[0][i] : 0.f) + res[0];
            float rr = (nch > 1 ? harm[1][i] : (nch > 0 ? harm[0][i] : 0.f)) + res[1];
            l *= amp[i]; rr *= amp[i];
            if (outR != nullptr) { outL[done + i] += l; outR[done + i] += rr; }
            else outL[done + i] += 0.5f * (l + rr);
        }

        // ---- advance ----
        double th1 = th0 + dTheta;
        a = aEnd;
        while (lp && a >= L.e)
        {
            // wrap: the phase of the output fundamental is shifted by the same amount the source phase jumps,
            // so the waveform stays continuous across the loop point
            const double before = a;
            a -= L.len;
            th1 -= wrap1 (M.thetaAt (before) - M.thetaAt (a));
        }
        theta = th1 - std::floor (th1);
        done += len;
        if (! lp && a >= (double) N) { active = false; break; }
        if (ended) { active = false; break; }
    }
}

void Voice::renderSampler (const SampleData& d, const VoiceParams& p, float bendTarget,
                           float* outL, float* outR, int n) noexcept
{
    const int N = d.numSamples();
    const int nch = std::min (2, d.numChannels());
    const double srcSr = d.source->sampleRate;
    const double k = srcSr / sr;

    adsr.setParams (p.attackMs, p.decayMs, p.sustain, p.releaseMs);
    const float normGain = p.normalize ? 0.89f / std::max (1e-6f, d.peak) : 1.f;
    const float targetGain = p.gain * normGain * velocity * uniGain;
    if (! initDone) { gainSm = targetGain; bendCur = bendTarget; initDone = true; }

    // loop points: snapped to pitch marks when the sample has them (same rule as the waveform view), else as set
    LoopInfo L;
    {
        double ls = (double) p.loopStartNorm * N, le = (double) p.loopEndNorm * N;
        if (le < ls) std::swap (ls, le);
        const auto lr = resolveLoop (d.source->map, N, p.loopStartNorm, p.loopEndNorm);
        if (lr.valid) { ls = lr.s; le = lr.e; }
        if (le - ls >= 64.0)
        {
            L.s = ls; L.e = le; L.len = le - ls;
            L.xf = std::max (1.0, std::min ((double) p.loopXfadeMs * 0.001 * srcSr, L.len * 0.5));
            L.active = p.loopOn;
        }
    }

    const float bendCoef = std::exp (-1.f / (0.005f * (float) sr));
    const float gainCoef = std::exp (-1.f / (0.010f * (float) sr));
    const float glideCoef = p.glideMs > 0.5f ? std::exp (-6.9f / (p.glideMs * 0.001f * (float) sr)) : 0.f;
    const double vibInc = (double) p.vibRate / sr;
    const float vibDepth = p.vibDepthCents * 0.01f;
    const double vibDelay = (double) p.vibDelayMs * 0.001 * sr, vibFade = 0.1 * sr;

    // ---- Speed Hold: grain length and start state ----
    const bool hold = p.speedHold;
    const int half = std::max (32, (int) (0.025 * sr));       // half a grain (about 25 ms)
    const int glen = half * 2;
    if (! hold) grainsReady = false;
    if (hold && ! grainsReady)
    {
        // grain 0 starts in the middle of its window (full level) at the start position, so that the attack of the
        // sample is not faded in; grain 1 starts at the same position with a window that fades in
        grainLen = glen; grainClock = 0;
        grains[0].pos = a; grains[0].age = half;
        grains[1].pos = a; grains[1].age = 0;               // starts now, half a grain behind grain 0
        grainsReady = true;
    }

    auto readAt = [&] (int c, double pos, bool lpOn) noexcept
    {
        const float* src = d.channels[(size_t) c].data();
        float s = readSample (src, N, pos);
        if (lpOn && pos >= L.e - L.xf)
        {
            const float w2 = crossW2 ((pos - (L.e - L.xf)) / L.xf);
            s = s * std::sqrt (1.f - w2) + readSample (src, N, pos - L.len) * std::sqrt (w2);   // equal power
        }
        return s;
    };

    for (int i = 0; i < n && active; ++i)
    {
        bendCur = bendTarget + (bendCur - bendTarget) * bendCoef;
        gainSm  = targetGain + (gainSm - targetGain) * gainCoef;
        glideOffset *= glideCoef;
        if (std::abs (glideOffset) < 1e-4f) glideOffset = 0.f;

        float vib = 0.f;
        if (vibDepth > 0.f)
        {
            const double onset = std::clamp ((vibTime - vibDelay) / vibFade, 0.0, 1.0);
            vib = vibDepth * (float) onset * (float) std::sin (2.0 * kPi * lfoPhase);
            lfoPhase += vibInc; if (lfoPhase >= 1.0) lfoPhase -= std::floor (lfoPhase);
        }
        vibTime += 1.0;

        const float semis = (float) (note_ - p.rootKey) + p.coarseSemis + detuneSemis + bendCur + vib + glideOffset;
        const double r = std::exp2 ((double) std::clamp (semis, -72.f, 72.f) / 12.0);

        const float env = adsr.next();
        if (! adsr.isActive()) { active = false; break; }

        if (L.active && ! loopArmed && a < L.e) loopArmed = true;
        const bool lp = L.active && loopArmed;
        // without Speed Hold the voice ends when the read position reaches the end; with Speed Hold the grains that
        // still play material before the head get one more grain length to fade out
        if (! lp && a >= (double) N + (hold ? k * (double) grainLen : 0.0)) { active = false; break; }

        float v[2] = { 0.f, 0.f };
        if (! hold)
        {
            for (int c = 0; c < nch; ++c) v[c] = readAt (c, a, lp && a >= L.e - L.xf);
        }
        else
        {
            for (int gi = 0; gi < 2; ++gi)
            {
                Grain& G = grains[gi];
                const float w = hannAt ((float) G.age / (float) grainLen);
                for (int c = 0; c < nch; ++c) v[c] += w * readAt (c, G.pos, lp && G.pos >= L.e - L.xf);
            }
        }
        if (nch == 1) v[1] = v[0];

        const float g = env * gainSm;
        if (outR != nullptr) { outL[i] += v[0] * g; outR[i] += v[1] * g; }
        else outL[i] += 0.5f * (v[0] + v[1]) * g;

        // the read head always moves at the source speed with Speed Hold, at the pitch speed without it
        a += hold ? k : k * r;
        while (lp && a >= L.e) a -= L.len;

        if (hold)
        {
            for (auto& G : grains)
            {
                ++G.age;
                G.pos += k * r;                                // the grain itself reads at the pitch speed
                if (lp) while (G.pos >= L.e) G.pos -= L.len;
                if (G.age >= grainLen)                         // grain finished: start a new one at the read head
                {
                    G.age = 0;
                    G.pos = a;
                }
            }
        }
    }
}
}
