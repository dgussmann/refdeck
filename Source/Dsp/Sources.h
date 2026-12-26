#pragma once
// Spectrum "Sources" overlay: which tracks in the Live set carry the energy in a chosen frequency range.
// Each RefDeck Send's audio (mono L+R sum, track fader applied) is turned into a power spectrum per FFT frame and
// kept two ways: a running average over the last ~10 s ("recent") and a sum since the last clear ("whole").
// No JUCE here so the self-test can build it.

#include "Profile.h"   // SimpleFft
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace refdeck
{

struct SourcePreset { const char* name; double lo, hi; };

// Preset ranges for the overlay, low to high
inline const std::vector<SourcePreset>& sourcePresets()
{
    static const std::vector<SourcePreset> p {
        { "Sub",        20,    60 },
        { "Mid bass",   60,   120 },
        { "Upper bass", 120,  250 },
        { "Low mids",   250,  500 },
        { "Mids",       500, 2000 },
        { "Upper mids", 2000, 5000 },
        { "Presence",   5000, 10000 },
        { "Air",        10000, 20000 },
    };
    return p;
}

// Turns a stream of mono samples into power spectra, one per FFT frame (no overlap: these are averages, not a display).
class SourceSpectrumBuilder
{
public:
    void prepare (double sampleRate)
    {
        fs = sampleRate > 0 ? sampleRate : 48000.0;
        const int order = fs > 60000.0 ? 14 : 13;           // ~5.9 Hz bins at 44.1/48 kHz: enough to split the sub
        N = 1 << order;
        fft = std::make_unique<SimpleFft> (order);
        window.resize ((size_t) N);
        double wsum = 0;
        for (int i = 0; i < N; ++i) { window[(size_t) i] = 0.5 - 0.5 * std::cos (2.0 * M_PI * i / (N - 1)); wsum += window[(size_t) i] * window[(size_t) i]; }
        norm = 2.0 / (wsum * N);                            // |X|^2 * norm ~ mean square of a sine in that bin
        bins = std::min (N / 2, (int) std::ceil (20000.0 * N / fs) + 1);
        re.assign ((size_t) N, 0.0); im.assign ((size_t) N, 0.0);
        buf.clear();
    }
    double sampleRate() const { return fs; }
    int fftSize() const { return N; }
    int numBins() const { return bins; }
    double binHz() const { return fs / N; }
    double frameSeconds() const { return (double) N / fs; }
    void clear() { buf.clear(); }

    template <typename Fn> void push (const float* x, int n, Fn&& onFrame)
    {
        buf.insert (buf.end(), x, x + n);
        size_t used = 0;
        while (buf.size() - used >= (size_t) N)
        {
            for (int i = 0; i < N; ++i) { re[(size_t) i] = buf[used + (size_t) i] * window[(size_t) i]; im[(size_t) i] = 0.0; }
            fft->perform (re.data(), im.data());
            power.resize ((size_t) bins);
            for (int k = 0; k < bins; ++k) power[(size_t) k] = (re[(size_t) k] * re[(size_t) k] + im[(size_t) k] * im[(size_t) k]) * norm;
            onFrame (power);
            used += (size_t) N;
        }
        if (used > 0) buf.erase (buf.begin(), buf.begin() + (long) used);
    }

private:
    double fs = 48000.0, norm = 1.0;
    int N = 8192, bins = 0;
    std::unique_ptr<SimpleFft> fft;
    std::vector<double> window, re, im, power;
    std::vector<float> buf;
};

class SourceStore
{
public:
    static constexpr double kRecentSeconds = 10.0;

    struct Row
    {
        std::string name;
        double share = 0;      // 0..1 of the selected range's energy among the tracks listed
        double relDb = 0;      // level in the range relative to the loudest track listed (0 = loudest)
        double levelDb = -200; // mean level in the range (dB, sine in a bin at 0 dBFS reads about 0)
        bool isGroup = false;
    };

    // one frame of a track (powers per bin, fader gain already applied)
    void add (const std::string& name, const std::vector<double>& p, double binHz, double frameSec, int64_t nowMs)
    {
        std::lock_guard<std::mutex> lk (m);
        if (std::abs (binHz - hz) > 1e-6) { tracks.clear(); hz = binHz; }
        auto& t = tracks[name];
        if (t.whole.size() != p.size()) { t.whole.assign (p.size(), 0.0); t.recent.assign (p.size(), 0.0); t.frames = 0; t.recentFill = 0; }
        const double a = std::min (1.0, frameSec / kRecentSeconds);
        for (size_t k = 0; k < p.size(); ++k) { t.whole[k] += p[k]; t.recent[k] += a * (p[k] - t.recent[k]); }
        ++t.frames;
        t.recentFill = std::min (1.0, t.recentFill + a);     // the running average starts from zero: scale it up until it's full
        t.lastMs = nowMs;
        ++generation;
    }

    // Live's group structure, muting (from the setup script)
    void setMeta (const std::string& name, bool isGroup, const std::string& parent, bool muted)
    {
        std::lock_guard<std::mutex> lk (m);
        auto it = tracks.find (name);
        if (it == tracks.end()) return;
        it->second.isGroup = isGroup; it->second.parent = parent; it->second.muted = muted;
    }

    void clear() { std::lock_guard<std::mutex> lk (m); tracks.clear(); ++generation; }
    uint64_t version() const { std::lock_guard<std::mutex> lk (m); return generation; }
    bool empty() const { std::lock_guard<std::mutex> lk (m); return tracks.empty(); }
    double measuredSeconds (double frameSec) const
    {
        std::lock_guard<std::mutex> lk (m);
        int64_t n = 0; for (auto& [k, t] : tracks) n = std::max (n, t.frames);
        return (double) n * frameSec;
    }

    // Who carries the energy between lo and hi Hz. groupsLevel = false: every track, groups left out;
    // true: groups and the tracks that sit in no group (each sound counted once either way).
    std::vector<Row> contributions (double lo, double hi, bool recent, bool groupsLevel) const
    {
        std::lock_guard<std::mutex> lk (m);
        std::vector<Row> rows;
        if (hz <= 0 || hi <= lo) return rows;
        std::set<std::string> measuredGroups;   // groups that have a send of their own
        for (auto& [name, t] : tracks) if (t.isGroup && t.frames > 0) measuredGroups.insert (name);
        for (auto& [name, t] : tracks)
        {
            if (t.muted || t.frames == 0) continue;
            if (name.size() > 6 && name.compare (name.size() - 6, 6, " [pre]") == 0) continue;   // same track before its devices
            // Groups: a track counts unless its group is measured itself (then the group stands in for it)
            if (groupsLevel ? (! t.parent.empty() && measuredGroups.count (t.parent) != 0) : t.isGroup) continue;
            const auto& v = recent ? t.recent : t.whole;
            const int k0 = std::max (1, (int) std::ceil (lo / hz - 0.5)), k1 = std::min ((int) v.size() - 1, (int) std::floor (hi / hz - 0.5));
            double e = 0; int nb = 0;
            for (int k = k0; k <= k1; ++k) { e += v[(size_t) k]; ++nb; }
            if (nb == 0)   // range narrower than a bin: use the bin it falls in
            {
                const int k = std::clamp ((int) std::lround (std::sqrt (lo * hi) / hz), 1, (int) v.size() - 1);
                e = v[(size_t) k]; nb = 1;
            }
            if (recent) e /= std::max (1e-9, t.recentFill); else e /= (double) t.frames;
            rows.push_back ({ name, e, 0, 0, t.isGroup });
        }
        double total = 0, top = 0;
        for (auto& r : rows) { total += r.share; top = std::max (top, r.share); }
        for (auto& r : rows)
        {
            const double e = r.share;
            r.levelDb = e > 1e-20 ? 10.0 * std::log10 (e) : -200.0;
            r.relDb = (e > 1e-20 && top > 0) ? 10.0 * std::log10 (e / top) : -200.0;
            r.share = total > 0 ? e / total : 0.0;
        }
        std::sort (rows.begin(), rows.end(), [] (const Row& a, const Row& b) { return a.share > b.share; });
        return rows;
    }

private:
    struct Track
    {
        std::vector<double> whole, recent;
        int64_t frames = 0, lastMs = 0;
        double recentFill = 0;
        bool isGroup = false, muted = false;
        std::string parent;
    };
    mutable std::mutex m;
    std::map<std::string, Track> tracks;
    double hz = 0;
    uint64_t generation = 0;
};

} // namespace refdeck
