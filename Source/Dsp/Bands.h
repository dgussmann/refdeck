#pragma once
// Frequency band layouts for the graph styles, and per-band statistics from FFT bins.

#include <algorithm>
#include <cmath>
#include <vector>

namespace refdeck
{

enum class GraphStyle { Plot = 0, Octave, ThirdOctave, Critical, MultiBand };

struct Band { double lo, hi, centre; };

inline std::vector<Band> makeBands (GraphStyle style)
{
    std::vector<Band> b;
    auto addEdges = [&b] (const std::vector<double>& edges)
    {
        for (size_t i = 0; i + 1 < edges.size(); ++i)
            b.push_back ({ edges[i], edges[i + 1], std::sqrt (edges[i] * edges[i + 1]) });
    };
    switch (style)
    {
        case GraphStyle::Plot: // 1/24-octave line
        {
            const int perOct = 24;
            const double lo = 20.0, hi = 20000.0;
            const int n = (int) std::ceil (std::log2 (hi / lo) * perOct);
            for (int i = 0; i < n; ++i)
            {
                const double c = lo * std::pow (2.0, (i + 0.5) / perOct);
                b.push_back ({ c / std::pow (2.0, 0.5 / perOct), c * std::pow (2.0, 0.5 / perOct), c });
            }
            break;
        }
        case GraphStyle::Octave:
            for (int k = -5; k <= 4; ++k)
            {
                const double c = 1000.0 * std::pow (2.0, k);
                b.push_back ({ c / std::sqrt (2.0), c * std::sqrt (2.0), c });
            }
            break;
        case GraphStyle::ThirdOctave:
            for (int k = -17; k <= 13; ++k)
            {
                const double c = 1000.0 * std::pow (2.0, k / 3.0);
                b.push_back ({ c / std::pow (2.0, 1.0 / 6.0), c * std::pow (2.0, 1.0 / 6.0), c });
            }
            break;
        case GraphStyle::Critical: // Bark scale critical bands
            addEdges ({ 20, 100, 200, 300, 400, 510, 630, 770, 920, 1080, 1270, 1480, 1720, 2000, 2320,
                        2700, 3150, 3700, 4400, 5300, 6400, 7700, 9500, 12000, 15500, 20000 });
            break;
        case GraphStyle::MultiBand: // sub / low / low-mid / mid / high-mid / high
            addEdges ({ 20, 60, 250, 500, 2000, 6000, 20000 });
            break;
    }
    return b;
}

inline const char* multiBandName (int i)
{
    static const char* n[] = { "Sub", "Low", "Low-mid", "Mid", "High-mid", "High" };
    return i >= 0 && i < 6 ? n[i] : "";
}

// Per-bin powers for one FFT frame of a stereo signal (all arrays numBins long).
struct BinFrame
{
    std::vector<float> pl, pr, cross, mid, side; // |L|^2, |R|^2, Re(L conj R), |M|^2, |S|^2
    void resize (size_t n) { pl.assign (n, 0); pr.assign (n, 0); cross.assign (n, 0); mid.assign (n, 0); side.assign (n, 0); }
};

struct BandStats
{
    double midPower = 0;    // summed (bars) or mean (plot) mid power
    double width = 0;       // side / (mid + side), 0 = mono, 0.5 = uncorrelated, 1 = all side
    double correlation = 1; // -1 .. +1
    double balance = 0;     // -1 = all left, 0 = centred, +1 = all right (power balance)
};

struct BinRange { int first, last; }; // inclusive

inline std::vector<BinRange> mapBandsToBins (const std::vector<Band>& bands, double binHz, int numBins)
{
    std::vector<BinRange> r;
    for (auto& b : bands)
    {
        int first = (int) std::ceil (b.lo / binHz), last = (int) std::floor (b.hi / binHz - 1e-9);
        if (last < first) first = last = (int) std::lround (b.centre / binHz); // band narrower than a bin
        first = std::clamp (first, 1, numBins - 1);
        last = std::clamp (last, first, numBins - 1);
        r.push_back ({ first, last });
    }
    return r;
}

inline BandStats bandStats (const BinFrame& f, BinRange br, bool meanPower)
{
    double l = 0, r = 0, x = 0, m = 0, s = 0;
    for (int i = br.first; i <= br.last; ++i)
    {
        l += f.pl[(size_t) i]; r += f.pr[(size_t) i]; x += f.cross[(size_t) i];
        m += f.mid[(size_t) i]; s += f.side[(size_t) i];
    }
    BandStats st;
    const int n = br.last - br.first + 1;
    st.midPower = meanPower ? m / n : m;
    st.width = (m + s) > 1e-20 ? s / (m + s) : 0.0;
    st.correlation = (l > 1e-20 && r > 1e-20) ? std::clamp (x / std::sqrt (l * r), -1.0, 1.0) : 1.0;
    st.balance = (l + r) > 1e-20 ? std::clamp ((r - l) / (l + r), -1.0, 1.0) : 0.0;
    return st;
}

} // namespace refdeck
