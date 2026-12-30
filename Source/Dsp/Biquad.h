// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <cmath>
#include <complex>
#include <vector>
namespace oto
{
struct FilterSettings
{
    bool  on = false;
    float hp = 20.f;      // high-pass cutoff (Hz), 20 = off
    float lp = 20000.f;   // low-pass cutoff (Hz), 20000 = off
    int   hpOrder = 16;   // slope = order * 6 dB/oct
    int   lpOrder = 16;
    // A side is bypassed only with the cutoff at its end AND the steepest slope (the default state).
    // With a gentler slope it also works at 20 Hz / 20 kHz.
    bool useHp() const noexcept { return on && (hp > 20.5f || hpOrder < 16); }
    bool useLp (double fs) const noexcept { return on && (lpOrder < 16 || (lp < 19990.f && lp < (float) (fs * 0.45))); }
    bool operator== (const FilterSettings& o) const noexcept
    {
        return on == o.on && hp == o.hp && lp == o.lp && hpOrder == o.hpOrder && lpOrder == o.lpOrder;
    }
};

// RBJ biquad (transposed direct form II, double precision)
struct Biquad
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    void set (int type, double fs, double fc, double q)
    {
        fc = std::fmin (std::fmax (fc, 10.0), fs * 0.45);
        q = std::fmax (q, 0.1);
        const double w = 6.283185307179586 * fc / fs, cw = std::cos (w), sw = std::sin (w), al = sw / (2.0 * q);
        double a0 = 1.0 + al;
        if (type == 0)      { b0 = (1 - cw) * 0.5; b1 = 1 - cw; b2 = b0; }
        else if (type == 1) { b0 = (1 + cw) * 0.5; b1 = -(1 + cw); b2 = b0; }
        else                { b0 = al; b1 = 0; b2 = -al; }
        a1 = -2.0 * cw; a2 = 1.0 - al;
        b0 /= a0; b1 /= a0; b2 /= a0; a1 /= a0; a2 /= a0;
    }
    // Frequency response at angular frequency w (radians per sample)
    std::complex<double> response (double w) const noexcept
    {
        const std::complex<double> z1i = std::polar (1.0, -w), z2i = std::polar (1.0, -2.0 * w);
        return (b0 + b1 * z1i + b2 * z2i) / (1.0 + a1 * z1i + a2 * z2i);
    }
    double process (double x) noexcept
    {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

// Butterworth filter of order 1..16 (6..96 dB/oct): second-order sections plus one first-order section for odd orders
struct ButterworthCascade
{
    static constexpr int kSections = 8;
    Biquad s[kSections];
    void set (int type, double fs, double fc, int order)
    {
        order = order < 1 ? 1 : (order > kSections * 2 ? kSections * 2 : order);
        for (auto& b : s) b = Biquad();
        const int pairs = order / 2;
        for (int k = 1; k <= pairs; ++k)
        {
            const double q = 1.0 / (2.0 * std::sin ((2.0 * k - 1.0) * 3.14159265358979323846 / (2.0 * order)));
            // Biquad::set clamps q to 0.1 or more; Butterworth q is always above 0.5
            s[k - 1].set (type, fs, fc, q);
        }
        if (order % 2 != 0)
        {
            const double f = std::fmin (std::fmax (fc, 10.0), fs * 0.45);
            const double t = std::tan (3.14159265358979323846 * f / fs);
            auto& b = s[pairs];
            b.b0 = (type == 0 ? t : 1.0) / (1.0 + t);
            b.b1 = type == 0 ? b.b0 : -b.b0;
            b.a1 = (t - 1.0) / (t + 1.0);
        }
    }
    std::complex<double> response (double w) const noexcept
    {
        std::complex<double> h (1.0, 0.0);
        for (const auto& b : s) h *= b.response (w);
        return h;
    }
    double process (double x) noexcept
    {
        for (auto& b : s) x = b.process (x);
        return x;
    }
};

// HP and LP can be active at the same time, 6..96 dB/oct each,
// applied offline to the whole sample (before pitch / formant processing).
inline void applyPreFilter (std::vector<float>& data, double fs, const FilterSettings& s)
{
    const bool useHp = s.useHp(), useLp = s.useLp (fs);
    if (! useHp && ! useLp) return;
    ButterworthCascade hp, lp;
    hp.set (1, fs, s.hp, s.hpOrder);
    lp.set (0, fs, s.lp, s.lpOrder);
    for (auto& v : data)
    {
        double x = (double) v;
        if (useHp) x = hp.process (x);
        if (useLp) x = lp.process (x);
        v = (float) x;
    }
}
}
