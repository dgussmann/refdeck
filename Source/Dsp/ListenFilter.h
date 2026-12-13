#pragma once
// Listening (audition) band-pass: Butterworth high-pass + low-pass cascades of order 6 (36 dB/oct)
// or 8 (48 dB/oct). Not a mixing EQ: it isolates a range so you can hear it alone.

#include "Loudness.h"
#include <cmath>

namespace refdeck
{

struct FilterRange { double lowHz, highHz; };

// Band: freq = centre, width in octaves.  LowPass / HighPass: freq = cutoff, width ignored.
enum class FilterType { Band = 0, LowPass, HighPass };

// What the filter lets through (for drawing / readouts): 0 or 1e9 mean "open".
inline FilterRange passRange (FilterType t, double freq, double widthOct)
{
    if (t == FilterType::LowPass)  return { 0.0, freq };
    if (t == FilterType::HighPass) return { freq, 1.0e9 };
    const double half = std::pow (2.0, widthOct * 0.5);
    return { freq / half, freq * half };
}

// centre (Hz) and width (octaves) -> edges
inline FilterRange filterEdges (double centreHz, double widthOct)
{
    const double half = std::pow (2.0, widthOct * 0.5);
    return { centreHz / half, centreHz * half };
}

class ListenFilter
{
public:
    static constexpr int kMaxSections = 4; // order 8

    void prepare (double sampleRate)
    {
        fs = sampleRate;
        curLogC = -1; // force coefficient update
        reset();
    }

    void reset()
    {
        for (auto& ch : hpS) for (auto& b : ch) b.reset();
        for (auto& ch : lpS) for (auto& b : ch) b.reset();
    }

    // Processes a stereo block in place; `wet` 0..1 ramps between dry and filtered.
    void process (float* L, float* R, int n, double centreHz, double widthOct, int slopeDbPerOct, bool on,
                  FilterType type = FilterType::Band)
    {
        const int order = std::clamp ((slopeDbPerOct / 12) * 2, 2, 8);   // 12/24/36/48 dB/oct = order 2/4/6/8
        if (order != curOrder || type != curType) { curOrder = order; curType = type; curLogC = -1; reset(); }

        const double targetLogC = std::log2 (std::max (10.0, centreHz));
        const double targetW = std::max (0.25, widthOct);
        const double targetWet = on ? 1.0 : 0.0;
        if (curLogC < 0) { curLogC = targetLogC; curW = targetW; update(); }

        constexpr int kSub = 32;
        for (int start = 0; start < n; start += kSub)
        {
            const int m = std::min (kSub, n - start);
            // smooth centre/width (≈20 ms) to avoid zipper noise while dragging
            const double a = 1.0 - std::exp (-(double) m / (0.02 * fs));
            const double newC = curLogC + (targetLogC - curLogC) * a;
            const double newW = curW + (targetW - curW) * a;
            if (std::abs (newC - curLogC) > 1e-5 || std::abs (newW - curW) > 1e-5) { curLogC = newC; curW = newW; update(); }

            const double wa = 1.0 - std::exp (-1.0 / (0.01 * fs));
            for (int i = start; i < start + m; ++i)
            {
                wet += (targetWet - wet) * wa;
                double l = L[i], r = R[i];
                double fl = l, fr = r;
                if (useHp) for (int s = 0; s < curOrder / 2; ++s) { fl = hpS[0][s].process (fl); fr = hpS[1][s].process (fr); }
                if (useLp) for (int s = 0; s < curOrder / 2; ++s) { fl = lpS[0][s].process (fl); fr = lpS[1][s].process (fr); }
                L[i] = (float) (l + (fl - l) * wet);
                R[i] = (float) (r + (fr - r) * wet);
            }
        }
        if (wet < 1e-6 && ! on) { wet = 0; reset(); }
    }

    // Measuring copies run fully filtered from the first sample (no fade-in)
    void snapOn() { wet = 1.0; }

    // magnitude response (for tests / drawing)
    double magnitudeAt (double hz) const
    {
        double mag = 1.0;
        auto biq = [hz, this] (const Biquad& b)
        {
            const double w = 2 * M_PI * hz / fs;
            const double cr = std::cos (w), ci = -std::sin (w), c2r = std::cos (2 * w), c2i = -std::sin (2 * w);
            const double nr = b.b0 + b.b1 * cr + b.b2 * c2r, ni = b.b1 * ci + b.b2 * c2i;
            const double dr = 1 + b.a1 * cr + b.a2 * c2r, di = b.a1 * ci + b.a2 * c2i;
            return std::sqrt ((nr * nr + ni * ni) / (dr * dr + di * di));
        };
        for (int s = 0; s < curOrder / 2; ++s)
        {
            if (useHp) mag *= biq (hpS[0][s]);
            if (useLp) mag *= biq (lpS[0][s]);
        }
        return mag;
    }

    void setImmediate (double centreHz, double widthOct, int slope, FilterType type = FilterType::Band)
    {
        curType = type;
        curOrder = std::clamp ((slope / 12) * 2, 2, 8);
        curLogC = std::log2 (centreHz); curW = widthOct; update();
    }

private:
    void update()
    {
        const auto e = passRange (curType, std::pow (2.0, curLogC), curW);
        const double nyq = fs * 0.5;
        useHp = e.lowHz > 15.0;
        useLp = e.highHz < std::min (22000.0, nyq * 0.95);
        const int sections = curOrder / 2;
        for (int s = 0; s < sections; ++s)
        {
            const double Q = 1.0 / (2.0 * std::cos ((2.0 * (s + 1) - 1.0) * M_PI / (2.0 * curOrder)));
            for (int c = 0; c < 2; ++c)
            {
                if (useHp) setRbj (hpS[c][s], std::clamp (e.lowHz, 5.0, nyq * 0.9), Q, true);
                if (useLp) setRbj (lpS[c][s], std::clamp (e.highHz, 10.0, nyq * 0.95), Q, false);
            }
        }
    }

    void setRbj (Biquad& b, double f, double Q, bool highpass) const
    {
        const double w0 = 2 * M_PI * f / fs, cw = std::cos (w0), alpha = std::sin (w0) / (2 * Q);
        const double a0 = 1 + alpha;
        if (highpass) { b.b0 = (1 + cw) / 2 / a0; b.b1 = -(1 + cw) / a0; b.b2 = b.b0; }
        else          { b.b0 = (1 - cw) / 2 / a0; b.b1 = (1 - cw) / a0;  b.b2 = b.b0; }
        b.a1 = -2 * cw / a0; b.a2 = (1 - alpha) / a0;
    }

    double fs = 48000.0;
    Biquad hpS[2][kMaxSections], lpS[2][kMaxSections];
    int curOrder = 8;
    FilterType curType = FilterType::Band;
    double curLogC = -1, curW = 2, wet = 0;
    bool useHp = true, useLp = true;
};

} // namespace refdeck
