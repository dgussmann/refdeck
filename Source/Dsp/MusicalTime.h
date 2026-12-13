#pragma once
// Bars / beats / sixteenths <-> seconds at a constant tempo (positions are 1-based like Ableton: 1.1.1 = song start).

#include <algorithm>
#include <cmath>

namespace refdeck
{

struct BarsBeats { int bar = 1, beat = 1, sixteenth = 1; double ms = 0.0; };

inline double quartersPerBeat (int den) { return 4.0 / std::max (1, den); }

inline BarsBeats secondsToBarsBeats (double sec, double bpm, int num, int den)
{
    BarsBeats r;
    if (bpm <= 0) return r;
    const double qpb = quartersPerBeat (den);
    const double qPerBar = qpb * std::max (1, num);
    const double q = std::max (0.0, sec) * bpm / 60.0;
    const double eps = 1e-9;
    r.bar = (int) std::floor (q / qPerBar + eps);
    double rem = q - r.bar * qPerBar;
    r.beat = (int) std::floor (rem / qpb + eps);
    rem -= r.beat * qpb;
    r.sixteenth = (int) std::floor (rem / 0.25 + eps);
    rem -= r.sixteenth * 0.25;
    r.ms = std::max (0.0, rem * 60000.0 / bpm);
    if (r.ms < 1e-6) r.ms = 0.0;
    r.bar += 1; r.beat += 1; r.sixteenth += 1;
    return r;
}

inline double barsBeatsToSeconds (const BarsBeats& b, double bpm, int num, int den)
{
    if (bpm <= 0) return 0.0;
    const double qpb = quartersPerBeat (den);
    const double q = (std::max (1, b.bar) - 1) * qpb * std::max (1, num)
                   + (std::max (1, b.beat) - 1) * qpb
                   + (std::max (1, b.sixteenth) - 1) * 0.25;
    return q * 60.0 / bpm + b.ms / 1000.0;
}

} // namespace refdeck
