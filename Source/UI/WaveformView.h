// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "Theme.h"
#include "../Dsp/SampleTypes.h"
#include "../Dsp/Fft.h"
#include <complex>

namespace oto::ui
{
// Waveform with draggable Start / Loop Start / Loop End markers.
// Loop markers are shown snapped to pitch marks, exactly where the engine will loop.
// The sample can be shown as Waveform or as Spectrogram (setSpectrogram). The markers, playheads, zoom and scroll work the same in both.
class WaveformView : public juce::Component
{
public:
    WaveformView (juce::RangedAudioParameter& pStart, juce::RangedAudioParameter& pLoopStart,
                  juce::RangedAudioParameter& pLoopEnd, juce::RangedAudioParameter& pLoopOn)
        : aStart (pStart,     [this] (float v) { vStart = v; repaint(); }, nullptr),
          aLs    (pLoopStart, [this] (float v) { vLs = v; repaint(); }, nullptr),
          aLe    (pLoopEnd,   [this] (float v) { vLe = v; repaint(); }, nullptr),
          aOn    (pLoopOn,    [this] (float v) { loopOn = v > 0.5f; repaint(); }, nullptr)
    {
        aStart.sendInitialUpdate(); aLs.sendInitialUpdate(); aLe.sendInitialUpdate(); aOn.sendInitialUpdate();
    }

    std::function<void()> onClickEmpty;
    int reserveRight = 0;                        // width kept free at the bottom right (the Wave / Spec switch of the page)
    std::function<void (bool)> onPreview;      // left click on the waveform: down / up

    ~WaveformView() override { if (previewing && onPreview) onPreview (false); }

    void setData (std::shared_ptr<const oto::SampleData> d, const juce::String& name)
    {
        const bool newSample = (data == nullptr) != (d == nullptr) || (data != nullptr && d != nullptr && data->source != d->source);
        if (newSample) { viewStart = 0.0; viewSpan = 1.0; }
        data = std::move (d); sampleName = name;
        rebuildPeaks(); repaint();
    }

    void resized() override { rebuildPeaks(); }

    // Waveform / Spectrogram
    void setSpectrogram (bool on)
    {
        if (on == specMode) return;
        specMode = on;
        specDirty = true;
        repaint();
    }
    bool isSpectrogram() const noexcept { return specMode; }

    void setPlayheads (const std::vector<float>& p)
    {
        if (p == playheads) return;
        playheads = p;
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto& P = pal();
        const auto b = getLocalBounds().toFloat();
        g.setColour (P.container);
        g.fillRoundedRectangle (b, 22.f);

        if (data == nullptr)
        {
            g.setColour (P.onSurfaceVariant);
            g.setFont (font (15.f, true));
            g.drawText (juce::String::fromUTF8 ("Drop an audio or video file here  /  click to open"), getLocalBounds(), juce::Justification::centred);
            g.setFont (font (12.5f));
            g.setColour (P.outline);
            g.drawText ("Audio: WAV  AIFF  FLAC  MP3  OGG     Video: MP4  MOV  MKV  WEBM  AVI", getLocalBounds().withTrimmedTop (40), juce::Justification::centred);
            return;
        }

        const auto in = inner();
        const float cy = in.getCentreY();

        // everything that follows is positioned through the zoomed view, so keep it inside the waveform area
        g.saveState();
        g.reduceClipRegion (juce::Rectangle<float> (in.getX() - 1.f, 0.f, in.getWidth() + 2.f, (float) getHeight()).toNearestInt());

        const bool spec = specMode;
        if (spec) paintSpectrogram (g, in);

        // loop region
        const float xS = xOf (effStart()), xL = xOf (snap (vLs)), xE = xOf (snap (vLe));
        const float lx0 = juce::jmin (xL, xE), lx1 = juce::jmax (xL, xE);
        if (! spec)
        {
            g.setColour (loopOn ? P.tertiaryContainer.withAlpha (isDark() ? 0.9f : 0.75f) : P.containerHigh.withAlpha (0.5f));
            g.fillRoundedRectangle (lx0, in.getY() - 4.f, lx1 - lx0, in.getHeight() + 8.f, 10.f);
        }
        else
        {
            if (loopOn)       // the loop region is a light tint over the spectrogram
            {
                g.setColour (P.tertiaryContainer.withAlpha (isDark() ? 0.38f : 0.42f));
                g.fillRect (juce::Rectangle<float> (lx0, in.getY(), lx1 - lx0, in.getHeight()).getIntersection (in));
            }
            // the part before Start is dimmed (the bars of the waveform are grey there)
            const float sx1 = juce::jlimit (in.getX(), in.getRight(), xS);
            g.setColour (P.container.withAlpha (0.55f));
            g.fillRect (juce::Rectangle<float> (in.getX(), in.getY(), sx1 - in.getX(), in.getHeight()));
        }

        // bars
        const float barW = 2.f, pitch = 3.f;
        for (size_t i = 0; ! spec && i < peaks.size(); ++i)
        {
            const float x = in.getX() + (float) i * pitch;
            const float top = cy - peaks[i].second * in.getHeight() * 0.5f;
            const float bot = cy - peaks[i].first  * in.getHeight() * 0.5f;
            const bool before = x < xS;
            g.setColour (before ? P.outlineVariant : P.primary.withAlpha (0.9f));
            g.fillRoundedRectangle (x, top, barW, juce::jmax (2.f, bot - top), 1.f);
        }

        // markers
        auto drawLoopMarker = [&] (float x, bool isStart)
        {
            g.setColour (loopOn ? P.tertiary : P.outline);
            g.fillRect (x - 1.f, in.getY() - 4.f, 2.f, in.getHeight() + 8.f);
            juce::Path flag;
            const float dir = isStart ? 1.f : -1.f;
            flag.addRoundedRectangle (isStart ? x - 1.f : x - 15.f, in.getY() - 8.f, 16.f, 14.f, 4.f);
            juce::ignoreUnused (dir);
            g.fillPath (flag);
            g.setColour (loopOn ? juce::Colour (isDark() ? 0xff00201a : 0xffffffff) : P.container);
            g.setFont (font (10.f, true));
            g.drawText (isStart ? "L" : "R", juce::Rectangle<float> (isStart ? x - 1.f : x - 15.f, in.getY() - 8.f, 16.f, 14.f), juce::Justification::centred);
        };
        drawLoopMarker (juce::jmin (xL, xE), true);
        drawLoopMarker (juce::jmax (xL, xE), false);

        g.setColour (P.onSurface);
        g.fillRect (xS - 1.f, in.getY() - 4.f, 2.f, in.getHeight() + 8.f);
        juce::Path tri;
        tri.addTriangle (xS - 6.f, in.getBottom() + 12.f, xS + 6.f, in.getBottom() + 12.f, xS, in.getBottom() + 3.f);
        g.fillPath (tri);

        // playheads of all sounding voices
        for (float ph : playheads)
        {
            const float x = xOf (ph);
            g.setColour (P.onSurface.withAlpha (0.9f));
            g.fillRect (x - 1.f, in.getY() - 4.f, 2.f, in.getHeight() + 8.f);
            g.fillEllipse (x - 4.5f, cy - 4.5f, 9.f, 9.f);
            g.setColour (P.container);
            g.fillEllipse (x - 2.f, cy - 2.f, 4.f, 4.f);
        }

        g.restoreState();

        // info
        const auto& s = *data->source;
        const double sec = (double) s.numSamples() / s.sampleRate;
        g.setColour (P.onSurfaceVariant);
        g.setFont (font (11.5f));
        g.drawText (juce::String (sec, 2) + " s   " + juce::String (s.sampleRate / 1000.0, 1) + " kHz   "
                    + (s.channels.size() > 1 ? "Stereo" : "Mono") + "   "
                    + juce::String ((int) std::count (s.map.voiced.begin(), s.map.voiced.end(), (uint8_t) 1)) + " pitch marks"
                    + (viewSpan < 0.9999 ? "   zoom x" + juce::String (1.0 / viewSpan, viewSpan < 0.1 ? 0 : 1) : juce::String()),
                    getLocalBounds().withTrimmedLeft (16).withTrimmedBottom (4), juce::Justification::bottomLeft);
#if JUCE_MAC
        g.drawText (getWidth() >= 900 ? "S start   L / R loop   Cmd+click narrow loop + on   Click: set Start + play   Wheel: zoom   Shift+Wheel: scroll"
                                      : "S start   L / R loop   Cmd+click narrow loop   Wheel: zoom", getLocalBounds().withTrimmedRight (16 + reserveRight).withTrimmedBottom (4), juce::Justification::bottomRight);
#else
        g.drawText (getWidth() >= 900 ? "S start   L / R loop   Ctrl+click narrow loop + on   Click: set Start + play   Wheel: zoom   Shift+Wheel: scroll"
                                      : "S start   L / R loop   Ctrl+click narrow loop   Wheel: zoom", getLocalBounds().withTrimmedRight (16 + reserveRight).withTrimmedBottom (4), juce::Justification::bottomRight);
#endif
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        setMouseCursor (data != nullptr && hit (e.position.x) != 0 ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);
    }
    // Mouse wheel over the waveform: horizontal zoom around the pointer. Shift + wheel (or a horizontal wheel) scrolls.
    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
    {
        if (data == nullptr || data->numSamples() <= 0) return;
        const auto in = inner();
        if (in.getWidth() < 1.f) return;

        const float dy = w.isReversed ? -w.deltaY : w.deltaY;
        const float dx = w.isReversed ? -w.deltaX : w.deltaX;
        if (e.mods.isShiftDown() || (dx != 0.f && dy == 0.f))
        {
            const float d = (e.mods.isShiftDown() && dy != 0.f) ? dy : dx;
            setView (viewStart - (double) d * viewSpan * 0.5, viewSpan);
            return;
        }
        if (dy == 0.f) return;

        const double t = juce::jlimit (0.0, 1.0, (double) (e.position.x - in.getX()) / (double) in.getWidth());
        const double anchor = viewStart + t * viewSpan;                      // the position under the pointer stays where it is
        const double span = juce::jlimit (minSpan(), 1.0, viewSpan * std::exp (-(double) dy * 1.1));
        setView (anchor - t * span, span);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (e.mods.isMiddleButtonDown())            // middle button drag = scroll the zoomed view
        {
            if (data != nullptr) { panning = true; panStart = viewStart; }
            return;
        }
        if (e.mods.isRightButtonDown()) return;
        if (data == nullptr) { if (onClickEmpty) onClickEmpty(); return; }
        if (e.mods.isLeftButtonDown() && (e.mods.isCtrlDown() || e.mods.isCommandDown()))
        {
            dragging = 0;
            applyNarrowestLoop (e.position.x);   // Ctrl + left click: narrowest loop around the clicked position
            return;
        }
        dragging = hit (e.position.x);
        if (dragging == 0)   // plain left click away from the markers: move Start here and play from here while held
        {
            aStart.setValueAsCompleteGesture (juce::jmin (normOf (e.position.x), startLimit()));
            if (onPreview) { previewing = true; onPreview (true); }
            return;
        }
        if (dragging == 1)   // grabbing the Start marker (e.g. clicking again at the same place) also plays from Start
        {
            aStart.beginGesture();
            if (onPreview) { previewing = true; onPreview (true); }
        }
        if (dragging == 2) aLs.beginGesture();
        if (dragging == 3) aLe.beginGesture();
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (panning)
        {
            const auto pin = inner();
            setView (panStart - (double) e.getDistanceFromDragStartX() / (double) juce::jmax (1.f, pin.getWidth()) * viewSpan, viewSpan);
            return;
        }
        if (dragging == 0) return;
        float n = normOf (e.position.x);
        const float gap = 0.002f;
        if (dragging == 1) aStart.setValueAsPartOfGesture (juce::jmin (n, startLimit()));   // Start never passes the loop start
        if (dragging == 2) aLs.setValueAsPartOfGesture (juce::jmin (n, vLe - gap));
        if (dragging == 3) aLe.setValueAsPartOfGesture (juce::jmax (n, vLs + gap));
    }
    void mouseUp (const juce::MouseEvent&) override
    {
        if (panning) { panning = false; return; }
        if (previewing) { previewing = false; if (onPreview) onPreview (false); }
        if (dragging == 1) aStart.endGesture();
        if (dragging == 2) aLs.endGesture();
        if (dragging == 3) aLe.endGesture();
        dragging = 0;
    }

private:
    // Narrowest valid loop containing the clicked position (also turns Sustain Loop on): one pitch period between two
    // neighbouring pitch marks (extended to more periods only if it would be shorter than 64 samples).
    void applyNarrowestLoop (float x)
    {
        const auto& m = data->source->map;
        const int n = (int) m.marks.size();
        const int N = data->numSamples();
        if (n < 2 || N <= 0) return;
        const double pos = (double) normOf (x) * (double) N;

        int i = (int) (std::upper_bound (m.marks.begin(), m.marks.end(), (int) pos) - m.marks.begin()) - 1;
        i = juce::jlimit (0, n - 2, i);
        int j = i + 1;
        while (m.marks[(size_t) j] - m.marks[(size_t) i] < 64 && j + 1 < n) ++j;
        while (m.marks[(size_t) j] - m.marks[(size_t) i] < 64 && i > 0) --i;
        if (m.marks[(size_t) j] - m.marks[(size_t) i] < 64) return;

        aLs.setValueAsCompleteGesture ((float) ((double) m.marks[(size_t) i] / (double) N));
        aLe.setValueAsCompleteGesture ((float) ((double) m.marks[(size_t) j] / (double) N));
        aOn.setValueAsCompleteGesture (1.f);      // and switch Sustain Loop on
    }

    // Start is limited to the loop start point while Sustain Loop is on
    float startLimit() const
    {
        if (data == nullptr) return 1.f;
        return oto::maxStartNorm (data->source->map, data->numSamples(), loopOn, vLs, vLe);
    }
    float effStart() const { return juce::jmin (vStart, startLimit()); }

    juce::Rectangle<float> inner() const { return getLocalBounds().toFloat().withTrimmedLeft (16).withTrimmedRight (16).withTrimmedTop (22).withTrimmedBottom (34); }
    // Zoomed view: viewStart / viewSpan are the visible part of the sample (0..1). 1 = whole sample.
    float xOf (float norm) const
    {
        const auto in = inner();
        return in.getX() + (float) (((double) norm - viewStart) / viewSpan) * in.getWidth();
    }
    float normOf (float x) const
    {
        const auto in = inner();
        const double t = (double) (x - in.getX()) / (double) juce::jmax (1.f, in.getWidth());
        return (float) juce::jlimit (0.0, 1.0, viewStart + t * viewSpan);
    }
    bool inView (float norm) const { return (double) norm >= viewStart - 1.0e-6 && (double) norm <= viewStart + viewSpan + 1.0e-6; }
    // Smallest visible range: one sample per bar column (at least 32 samples)
    double minSpan() const
    {
        const int N = data != nullptr ? data->numSamples() : 0;
        if (N <= 0) return 1.0;
        const double cols = (double) juce::jmax (1, (int) (inner().getWidth() / 3.f));
        return juce::jmin (1.0, juce::jmax (32.0, cols) / (double) N);
    }
    void setView (double start, double span)
    {
        span = juce::jlimit (minSpan(), 1.0, span);
        start = juce::jlimit (0.0, 1.0 - span, start);
        if (start == viewStart && span == viewSpan) return;
        viewStart = start; viewSpan = span;
        rebuildPeaks();
        repaint();
    }
    float snap (float norm) const
    {
        if (data == nullptr || data->numSamples() == 0) return norm;
        const double N = (double) data->numSamples();
        return (float) (oto::snapToMark (data->source->map, (double) norm * N) / N);
    }
    int hit (float x) const
    {
        const float ns[3] = { effStart(), snap (vLs), snap (vLe) };
        int best = 0; float bd = 10.f;
        // loop markers take priority over start when they overlap
        const int order[3] = { 1, 2, 0 };
        for (int k : order)
        {
            if (! inView (ns[k])) continue;
            const float d = std::abs (x - xOf (ns[k]));
            if (d < bd) { bd = d; best = k + 1; }
        }
        return best;
    }

    // ---------------- Spectrogram ----------------
    // Short-time Fourier transform of the visible part of the sample (mono mix, Hann window, one column per pixel).
    // The frequency axis is log-like (mel type: ln (1 + f / 700)), so the low range does not take a large part of the height.
    // The level is relative to the peak of the sample (0 dB = a sine wave at the peak level).
    // Every pixel is the value of one FFT bin (no smoothing between pixels); the level only changes the colour.
    static double specU (double hz) { return std::log (1.0 + hz / (double) kSpecF0); }
    static double specHz (double u) { return (double) kSpecF0 * (std::exp (u) - 1.0); }
    static constexpr float kSpecMinHz = 40.f, kSpecRangeDb = 66.f, kSpecF0 = 700.f;

    void rebuildSpec()
    {
        specDirty = false;
        specVals.clear();
        specCols = specRows = 0;
        specImage = juce::Image();
        specImgOk = false;
        if (! specMode || data == nullptr || data->source == nullptr || data->numSamples() == 0 || getWidth() < 40) return;

        const auto in = inner();
        const int cols = juce::jlimit (1, 2400, (int) in.getWidth());      // one column per pixel: no scaling, so no blur
        const int rows = juce::jlimit (16, 1200, (int) in.getHeight());
        const int N = data->numSamples();
        const double sr = juce::jmax (8000.0, data->source->sampleRate);
        const int fftN = sr > 60000.0 ? 8192 : 4096;      // narrow bins: close frequency components stay apart
        const int half = fftN / 2;
        specMaxHz = (float) juce::jmin (sr * 0.5, 20000.0);

        if (specFft == nullptr || specFft->size() != fftN)
        {
            specFft = std::make_unique<oto::Fft> (fftN);
            specWin.assign ((size_t) fftN, 0.0);
            for (int i = 0; i < fftN; ++i)
                specWin[(size_t) i] = 0.5 - 0.5 * std::cos (6.283185307179586 * (double) i / (double) fftN);
        }
        double winSum = 0.0;
        for (double w : specWin) winSum += w;

        // first and last bin (as a position) of every row of the picture; row 0 is the highest frequency
        std::vector<double> binLo ((size_t) rows), binHi ((size_t) rows);
        const double u0 = specU ((double) kSpecMinHz), u1 = specU ((double) specMaxHz);
        for (int r = 0; r < rows; ++r)
        {
            const double fHi = specHz (u0 + (u1 - u0) * (1.0 - (double) r / (double) rows));
            const double fLo = specHz (u0 + (u1 - u0) * (1.0 - (double) (r + 1) / (double) rows));
            binHi[(size_t) r] = juce::jmin ((double) half, fHi * (double) fftN / sr);
            binLo[(size_t) r] = juce::jmin (binHi[(size_t) r], fLo * (double) fftN / sr);
        }

        const int nch = data->numChannels();
        const double inv = nch > 0 ? 1.0 / (double) nch : 0.0;
        const double norm = 2.0 / juce::jmax (1.0e-9, winSum) / (double) juce::jmax (1.0e-6f, data->peak);
        const double first = viewStart * (double) N, span = viewSpan * (double) N;

        std::vector<std::complex<double>> buf ((size_t) fftN);
        std::vector<float> mag ((size_t) half + 1);
        specVals.assign ((size_t) cols * (size_t) rows, 0);

        for (int c = 0; c < cols; ++c)
        {
            const int centre = (int) (first + span * ((double) c + 0.5) / (double) cols);
            const int s0 = centre - half;
            for (int k = 0; k < fftN; ++k)
            {
                const int idx = s0 + k;
                double v = 0.0;
                if (idx >= 0 && idx < N)
                {
                    for (int ch = 0; ch < nch; ++ch) v += (double) data->channels[(size_t) ch][(size_t) idx];
                    v *= inv;
                }
                buf[(size_t) k] = std::complex<double> (v * specWin[(size_t) k], 0.0);
            }
            specFft->forward (buf.data());
            for (int b = 0; b <= half; ++b) mag[(size_t) b] = (float) (std::abs (buf[(size_t) b]) * norm);

            for (int r = 0; r < rows; ++r)
            {
                const double lo = binLo[(size_t) r], hi = binHi[(size_t) r];
                float m = 0.f;
                if (hi - lo < 1.0)       // fewer than one bin in this row: the nearest bin (no interpolation)
                    m = mag[(size_t) juce::jlimit (0, half, (int) std::lround (0.5 * (lo + hi)))];
                else                      // several bins: the strongest one
                {
                    const int b0 = juce::jmax (0, (int) std::ceil (lo)), b1 = juce::jmin (half, (int) std::floor (hi));
                    for (int b = b0; b <= b1; ++b) m = juce::jmax (m, mag[(size_t) b]);
                }
                const float db = 20.f * std::log10 (m + 1.0e-7f);
                const float v = juce::jlimit (0.f, 1.f, (db + kSpecRangeDb) / kSpecRangeDb);
                specVals[(size_t) c * (size_t) rows + (size_t) r] = (juce::uint8) (v * 255.f + 0.5f);
            }
        }
        specCols = cols;
        specRows = rows;
    }

    // The picture is made from the levels with the colours of the current theme (quiet = card colour, loud = accent, loudest = text colour)
    void ensureSpecImage()
    {
        if (specCols <= 0 || specRows <= 0) return;
        if (specImgOk && specImgDark == isDark() && juce::exactlyEqual (specImgHue, accentHue())) return;

        const auto& P = pal();
        // Flat look: the level is the opacity of a calm accent colour over the card colour. Quiet = card colour (nothing is drawn
        // below a threshold), loud = accent, loudest = accent a little lighter (darker in the light theme). No glow, no blur.
        const juce::Colour accent = P.primary.withMultipliedSaturation (0.75f);
        const juce::Colour top = accent.interpolatedWith (P.onSurface, 0.22f);
        juce::Colour lut[256];
        for (int i = 0; i < 256; ++i)
        {
            const float v = (float) i / 255.f;
            const float a = std::pow (juce::jlimit (0.f, 1.f, (v - 0.16f) / 0.84f), 1.5f);
            lut[i] = P.container.interpolatedWith (accent, juce::jmin (1.f, a / 0.8f))
                                .interpolatedWith (top, juce::jlimit (0.f, 1.f, (a - 0.8f) / 0.2f));
        }

        specImage = juce::Image (juce::Image::RGB, specCols, specRows, false);
        {
            juce::Image::BitmapData bd (specImage, juce::Image::BitmapData::writeOnly);
            for (int x = 0; x < specCols; ++x)
                for (int y = 0; y < specRows; ++y)
                    bd.setPixelColour (x, y, lut[specVals[(size_t) x * (size_t) specRows + (size_t) y]]);
        }
        specImgOk = true;
        specImgDark = isDark();
        specImgHue = accentHue();
    }

    void paintSpectrogram (juce::Graphics& g, juce::Rectangle<float> in)
    {
        if (specDirty) rebuildSpec();
        ensureSpecImage();
        const auto& P = pal();

        g.saveState();
        juce::Path clip;
        clip.addRoundedRectangle (in, 8.f);
        g.reduceClipRegion (clip);
        if (specImgOk && specImage.isValid())
        {
            g.drawImageAt (specImage, juce::roundToInt (in.getX()), juce::roundToInt (in.getY()));
        }
        else
        {
            g.setColour (P.containerHigh.withAlpha (0.5f));
            g.fillRect (in);
        }

        // frequency grid and labels
        if (specMaxHz > kSpecMinHz)
        {
            struct Line { float hz; const char* text; };
            static const Line lines[] = { { 100.f, "100" }, { 200.f, "200" }, { 500.f, "500" }, { 1000.f, "1k" },
                                          { 2000.f, "2k" }, { 5000.f, "5k" }, { 10000.f, "10k" } };
            const double u0 = specU ((double) kSpecMinHz), u1 = specU ((double) specMaxHz);
            g.setFont (font (10.f, true));
            float lastTagY = 1.0e9f;      // centre of the label drawn last (the lines are walked from low to high frequency)
            for (const auto& ln : lines)
            {
                if (ln.hz <= kSpecMinHz || ln.hz >= specMaxHz * 0.98f) continue;
                const float y = in.getBottom() - in.getHeight() * (float) ((specU ((double) ln.hz) - u0) / (u1 - u0));
                g.setColour (P.onSurface.withAlpha (0.06f));
                g.fillRect (in.getX(), std::floor (y), in.getWidth(), 1.f);
                if (lastTagY - y < 16.f) continue;      // the label would overlap the one below it (e.g. 100 and 200 in a low view): the line stays, the label is left out
                lastTagY = y;
                const auto tag = juce::Rectangle<float> (in.getX() + 4.f, y - 7.f, 26.f, 14.f);
                g.setColour (P.container.withAlpha (0.75f));
                g.fillRoundedRectangle (tag, 5.f);
                g.setColour (P.onSurfaceVariant);
                g.drawText (ln.text, tag, juce::Justification::centred);
            }
        }
        g.restoreState();
    }

    // Bars of the visible range only (min / max per column), normalised with the peak of the whole sample
    // Spectrogram helpers follow below; rebuildPeaks() refreshes both views
    void rebuildPeaks()
    {
        rebuildBars();
        specDirty = true;            // the spectrogram is rebuilt when it is painted (once, even after several changes)
        if (specMode) repaint();
    }
    void rebuildBars()
    {
        peaks.clear();
        if (data == nullptr || data->numSamples() == 0 || getWidth() < 40) return;
        const auto in = inner();
        const int cols = juce::jmax (1, (int) (in.getWidth() / 3.f));
        const int N = data->numSamples();
        const double first = viewStart * (double) N, span = viewSpan * (double) N;
        const float mx = juce::jmax (1e-6f, data->peak);
        peaks.resize ((size_t) cols);
        for (int c = 0; c < cols; ++c)
        {
            const int s0 = juce::jlimit (0, N - 1, (int) (first + span * (double) c / (double) cols));
            const int s1 = juce::jlimit (s0 + 1, N, (int) (first + span * (double) (c + 1) / (double) cols));
            const int stride = juce::jmax (1, (s1 - s0) / 256);
            float lo = 0.f, hi = 0.f;
            for (auto& ch : data->channels)
                for (int i = s0; i < s1; i += stride) { lo = juce::jmin (lo, ch[(size_t) i]); hi = juce::jmax (hi, ch[(size_t) i]); }
            peaks[(size_t) c] = { juce::jlimit (-1.f, 1.f, lo / mx), juce::jlimit (-1.f, 1.f, hi / mx) };
        }
    }

    std::shared_ptr<const oto::SampleData> data;
    juce::String sampleName;
    std::vector<std::pair<float, float>> peaks;   // (min, max) normalised

    // Spectrogram (only built while it is shown)
    bool specMode = false, specDirty = true;
    std::vector<juce::uint8> specVals;            // level 0..255, column by column (row 0 = highest frequency)
    int specCols = 0, specRows = 0;
    float specMaxHz = 20000.f;
    std::unique_ptr<oto::Fft> specFft;
    std::vector<double> specWin;
    juce::Image specImage;
    bool specImgOk = false, specImgDark = false;
    float specImgHue = -1.f;
    float vStart = 0.f, vLs = 0.35f, vLe = 0.65f;
    bool loopOn = false;
    int dragging = 0;
    bool previewing = false;
    double viewStart = 0.0, viewSpan = 1.0;     // visible part of the sample (zoom)
    bool panning = false;
    double panStart = 0.0;
    std::vector<float> playheads;
    juce::ParameterAttachment aStart, aLs, aLe, aOn;
};
}
