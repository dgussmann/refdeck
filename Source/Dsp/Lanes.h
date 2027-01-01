#pragma once
// Track lanes: whole-song loudness / dynamics timelines for individual tracks (from RefDeck Send) and the main output.
//
// Audio is reduced to one small "frame" every 100 ms of song time: sample peak, K-weighted energy (BS.1770, for
// momentary / short-term loudness and PSR), plain energy (RMS, crest factor) and energy in four bands. Frames are
// indexed by song position, so a play-through fills the timeline bar by bar and playing a section again replaces it.
// Plain C++ (no JUCE) so it can be unit-tested.

#include "Loudness.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace refdeck
{

constexpr double kLaneHopSec = 0.1;      // one frame per 100 ms of song time
constexpr int    kLaneMaxFrames = 36000; // one hour
constexpr int    kLaneBands = 4;         // below 70 Hz, 70-250 Hz, 250 Hz-4 kHz, above 4 kHz
inline const char* laneBandName (int b) { static const char* n[] = { "Sub (<70 Hz)", "Low (70-250 Hz)", "Mid (250 Hz-4 kHz)", "High (>4 kHz)" }; return n[b]; }

struct LaneFrame
{
    float peak = 0;              // sample peak (linear)
    float energyK = 0;           // K-weighted mean square, summed over channels (BS.1770 loudness = -0.691 + 10 log10)
    float energy = 0;            // plain mean square per channel (RMS^2)
    float band[kLaneBands] {};   // mean square per band (same scale as energy)
    bool valid = false;
};

// Turns audio stamped with song positions into frames. Stereo (main output) or mono (a Send's L+R sum: its energies
// are scaled as if the sound were centred in stereo, so a track and the main output read on the same loudness scale).
class LaneFrameBuilder
{
public:
    void prepare (double fs)
    {
        rate = fs > 0 ? fs : 48000.0;
        hop = std::max<int64_t> (1, (int64_t) std::llround (rate * kLaneHopSec));
        for (int c = 0; c < 2; ++c)
        {
            makeKWeighting (rate, kShelf[c], kHp[c]);
            butter4 (rate, 70.0, true, lp70[c]);
            butter4 (rate, 250.0, true, lp250[c]);
            butter4 (rate, 4000.0, false, hp4k[c]);
        }
        restart();
    }
    double sampleRate() const { return rate; }
    int64_t hopSamples() const { return hop; }

    void restart()
    {
        for (int c = 0; c < 2; ++c)
        {
            kShelf[c].reset(); kHp[c].reset();
            for (int s = 0; s < 2; ++s) { lp70[c][s].reset(); lp250[c][s].reset(); hp4k[c][s].reset(); }
        }
        expect = INT64_MIN; count = 0; acc = Acc();
        settle = (int) (rate * 0.05);   // let the filters settle after a jump before trusting a frame
    }

    // R == nullptr: mono. songSample = song position of L[0]. emit (frameIndex, frame) for each completed frame.
    template <typename Emit> void push (const float* L, const float* R, int n, int64_t songSample, Emit&& emit)
    {
        if (n <= 0) return;
        if (songSample != expect) restart();
        expect = songSample + n;
        const int chans = R != nullptr ? 2 : 1;
        const double monoScale = R != nullptr ? 1.0 : 2.0;   // mono sum of a centred stereo sound: 2 channels' worth
        for (int i = 0; i < n; ++i)
        {
            const int64_t pos = songSample + i;
            double kE = 0, e = 0, b0 = 0, b1 = 0, b3 = 0;
            float pk = 0;
            for (int c = 0; c < chans; ++c)
            {
                const double x = c == 0 ? L[i] : R[i];
                pk = std::max (pk, (float) std::abs (x));
                const double k = kHp[c].process (kShelf[c].process (x));
                kE += k * k;
                e += x * x;
                const double l70 = lp70[c][1].process (lp70[c][0].process (x));
                const double l250 = lp250[c][1].process (lp250[c][0].process (x));
                const double h4 = hp4k[c][1].process (hp4k[c][0].process (x));
                b0 += l70 * l70; b1 += l250 * l250; b3 += h4 * h4;
            }
            if (pos < 0) continue;
            if (settle > 0) { --settle; }
            else
            {
                acc.peak = std::max (acc.peak, pk);
                acc.kE += kE; acc.e += e; acc.b0 += b0; acc.b250 += b1; acc.b3 += b3;
                ++count;
            }
            if ((pos + 1) % hop == 0)    // last sample of a frame
            {
                if (count >= hop * 9 / 10) emit (pos / hop, finish (monoScale, chans));
                count = 0; acc = Acc();
            }
        }
    }

private:
    struct Acc { float peak = 0; double kE = 0, e = 0, b0 = 0, b250 = 0, b3 = 0; };

    LaneFrame finish (double monoScale, int chans) const
    {
        LaneFrame f;
        const double inv = 1.0 / (double) std::max<int64_t> (1, count);
        f.peak = acc.peak;
        f.energyK = (float) (acc.kE * inv * monoScale);
        // per-channel scale for RMS and bands (so a stereo and a mono source read the same)
        const double per = inv * (chans == 2 ? 0.5 : 1.0);
        f.energy = (float) (acc.e * per);
        const double sub = acc.b0 * per, upTo250 = acc.b250 * per, high = acc.b3 * per, all = acc.e * per;
        f.band[0] = (float) sub;
        f.band[1] = (float) std::max (0.0, upTo250 - sub);
        f.band[3] = (float) high;
        f.band[2] = (float) std::max (0.0, all - upTo250 - high);
        f.valid = true;
        return f;
    }

    // 4th-order Butterworth as two biquads (Q 0.5412, 1.3066)
    static void butter4 (double fs, double fc, bool lowpass, Biquad* s)
    {
        const double qs[2] = { 0.5411961, 1.3065630 };
        for (int k = 0; k < 2; ++k)
        {
            const double w = 2.0 * M_PI * fc / fs, cw = std::cos (w), al = std::sin (w) / (2.0 * qs[k]);
            const double a0 = 1.0 + al;
            if (lowpass) { s[k].b0 = (1 - cw) / 2 / a0; s[k].b1 = (1 - cw) / a0; s[k].b2 = s[k].b0; }
            else         { s[k].b0 = (1 + cw) / 2 / a0; s[k].b1 = -(1 + cw) / a0; s[k].b2 = s[k].b0; }
            s[k].a1 = -2 * cw / a0; s[k].a2 = (1 - al) / a0;
        }
    }

    double rate = 48000;
    int64_t hop = 4800, expect = INT64_MIN, count = 0;
    int settle = 0;
    Acc acc;
    Biquad kShelf[2], kHp[2], lp70[2][2], lp250[2][2], hp4k[2][2];
};

// What a lane shows in one screen column (or at one moment)
struct LaneColumn
{
    bool valid = false;
    float peakDb = -100;       // highest sample peak in the column (dBFS)
    float momentary = -100;    // highest momentary loudness (400 ms) in the column (LUFS)
    float shortTerm = -100;    // short-term loudness (3 s) at the column (LUFS)
    float psr = 0;             // peak (last 3 s) minus short-term loudness, lowest in the column (dB)
    float crest = 0;           // peak minus RMS over the column (dB)
    float bandShare[kLaneBands] {};   // share of the column's energy per band (0-1)
};

// Summary of a stretch of song on one lane
struct LaneStats
{
    bool valid = false;
    double seconds = 0;        // captured time in the range
    float loudness = -100;     // gated loudness of the range (LUFS, BS.1770 gating on 400 ms blocks)
    float maxShortTerm = -100;
    float peakDb = -100;
    float psrMedian = 0, psrMin = 0;
    float pctAtTarget = 0;     // share of the time with PSR at or above the target (%)
    float crest = 0;           // peak minus RMS over the range (dB)
    float bandShare[kLaneBands] {};
};

// Who makes up the main output: per screen column, each track's share of the loudness energy (Contribution),
// of the energy between the hits (Body), or which track owns the hits that reach the top of the main output (Peaks).
enum class LaneBreakdownMode { Contribution = 0, Body, Peaks };
enum class LaneLevel { Tracks = 0, Buses };   // Tracks: every track, groups left out; Buses: groups and top-level tracks

struct LaneBreakdown
{
    std::vector<std::string> names;          // participating lanes
    std::vector<uint32_t> colours;
    struct Col { bool valid = false; std::vector<float> share; };   // per name, sums to 1 (Peaks: share of the hits)
    std::vector<Col> cols;
    std::vector<float> total;                // per name over the whole range
    int framesUsed = 0;                      // frames that counted (Peaks: hits; Body: frames between hits)
    bool needsMain = false;                  // Body / Peaks need the main output captured
};

struct Lane
{
    std::string name;
    uint32_t colour = 0;
    bool isMain = false;
    bool isGroup = false;        // a Live group track (carries its tracks' sum)
    bool isRef = false;          // a reference file: its own timeline, not saved (recomputed from the file)
    bool muted = false;          // muted in Live: its Send still measures it (it sits before the mute), but it never reaches the main output
    bool stale = false;          // no track of this name is in the Live set any more (recorded from an earlier version of the set)
    std::string parent;          // the group a track sits in ("" = top level)
    int64_t lastUpdateMs = 0;
    std::vector<LaneFrame> frames;      // index = song position / 100 ms
};

// All lanes, shared between the capture thread, the audio thread's drain and the UI.
class LaneStore
{
public:
    static constexpr const char* kMainName = "Main";

    void add (const std::string& name, int64_t idx, const LaneFrame& f, uint32_t colour = 0, bool isMain = false, int64_t nowMs = 0)
    {
        if (idx < 0 || idx >= kLaneMaxFrames) return;
        std::lock_guard<std::mutex> lk (m);
        auto& l = lanes[name];
        if (l.name.empty()) { l.name = name; l.isMain = isMain; }
        if (colour != 0) l.colour = colour;
        if ((int64_t) l.frames.size() <= idx) l.frames.resize ((size_t) idx + 1);
        l.frames[(size_t) idx] = f;
        l.lastUpdateMs = nowMs;
        ++generation;
    }

    void setMeta (const std::string& name, bool isGroup, const std::string& parent, bool muted = false)
    {
        std::lock_guard<std::mutex> lk (m);
        auto it = lanes.find (name);
        if (it == lanes.end() || (it->second.isGroup == isGroup && it->second.parent == parent && it->second.muted == muted)) return;
        it->second.isGroup = isGroup; it->second.parent = parent; it->second.muted = muted; ++generation;
    }

    // a reference file's frames, replacing any earlier ones for that name
    void setReference (const std::string& name, std::vector<LaneFrame> frames)
    {
        std::lock_guard<std::mutex> lk (m);
        auto& l = lanes[name];
        l.name = name; l.isRef = true; l.frames = std::move (frames);
        ++generation;
    }
    bool has (const std::string& name) const { std::lock_guard<std::mutex> lk (m); return lanes.count (name) != 0; }

    void clear()   // keeps the references (they come from the files, not from playing the song)
    {
        std::lock_guard<std::mutex> lk (m);
        for (auto it = lanes.begin(); it != lanes.end();) it = it->second.isRef ? std::next (it) : lanes.erase (it);
        ++generation;
    }
    void remove (const std::string& name) { std::lock_guard<std::mutex> lk (m); lanes.erase (name); ++generation; }

    // Marks every recorded track lane whose track is no longer in the Live set (exists(name) == false) as stale:
    // left out of shares, track tables and advice. The main output and references are never stale.
    template <typename Fn> void markStale (Fn&& exists)
    {
        std::lock_guard<std::mutex> lk (m);
        for (auto& [k, l] : lanes)
        {
            if (l.isMain || l.isRef) continue;
            const bool st = ! exists (l.name);
            if (st != l.stale) { l.stale = st; ++generation; }
        }
    }

    // a lane's own end: the last captured frame of that lane (the main output = how far the song has been played)
    double extentSec (const std::string& name) const
    {
        std::lock_guard<std::mutex> lk (m);
        auto it = lanes.find (name);
        if (it == lanes.end()) return 0.0;
        const auto& fr = it->second.frames;
        for (size_t i = fr.size(); i > 0; --i) if (fr[i - 1].valid) return (double) i * kLaneHopSec;
        return 0.0;
    }
    uint64_t gen() const { std::lock_guard<std::mutex> lk (m); return generation; }

    struct Info { std::string name; uint32_t colour = 0; bool isMain = false; int64_t lastUpdateMs = 0; double capturedSec = 0; bool isGroup = false, isRef = false; std::string parent; bool muted = false; bool stale = false; };
    std::vector<Info> list() const
    {
        std::lock_guard<std::mutex> lk (m);
        std::vector<Info> v;
        for (auto& [k, l] : lanes)
        {
            int n = 0; for (auto& f : l.frames) n += f.valid ? 1 : 0;
            v.push_back ({ l.name, l.colour, l.isMain, l.lastUpdateMs, n * kLaneHopSec, l.isGroup, l.isRef, l.parent, l.muted, l.stale });
        }
        return v;
    }

    // seconds from song start to the end of the last captured frame on any lane
    double extentSec() const
    {
        std::lock_guard<std::mutex> lk (m);
        return extentSecUnlocked();
    }
    double extentSecUnlocked() const
    {
        size_t n = 0;
        for (auto& [k, l] : lanes) if (! l.isRef) for (size_t i = l.frames.size(); i > n; --i) if (l.frames[i - 1].valid) { n = i; break; }
        return n * kLaneHopSec;
    }

    // Like extentSec, but ignores a few stray frames far past the song (a jump of the playhead): the song ends where the
    // last stretch with real content ends - at least 2 s of frames within 10 s.
    double contentExtentSec() const
    {
        std::lock_guard<std::mutex> lk (m);
        size_t n = 0;
        for (auto& [k, l] : lanes) if (! l.isRef) n = std::max (n, l.frames.size());
        if (n == 0) return 0.0;
        std::vector<char> cnt (n, 0);
        for (auto& [k, l] : lanes) if (! l.isRef) for (size_t i = 0; i < l.frames.size(); ++i) if (l.frames[i].valid) cnt[i] = 1;
        const int64_t W = (int64_t) std::llround (10.0 / kLaneHopSec), need = (int64_t) std::llround (2.0 / kLaneHopSec);
        int64_t run = 0, j = (int64_t) n - 1;
        for (int64_t i = (int64_t) n - 1; i >= 0; --i)
        {
            run += cnt[(size_t) i];
            if (j - i + 1 > W) { run -= cnt[(size_t) j]; --j; }
            if (run >= need) { for (int64_t k = j; k >= i; --k) if (cnt[(size_t) k]) return (double) (k + 1) * kLaneHopSec; }
        }
        return extentSecUnlocked();
    }

    // one column per pixel for t0..t1 seconds
    std::vector<LaneColumn> columns (const std::string& name, double t0, double t1, int px, float /*psrTarget*/ = 8.0f) const
    {
        std::vector<LaneColumn> out ((size_t) std::max (0, px));
        if (px <= 0 || t1 <= t0) return out;
        std::lock_guard<std::mutex> lk (m);
        auto it = lanes.find (name);
        if (it == lanes.end()) return out;
        const auto& fr = it->second.frames;
        const int64_t N = (int64_t) fr.size();
        const double fps = 1.0 / kLaneHopSec;
        for (int x = 0; x < px; ++x)
        {
            const double a = t0 + (t1 - t0) * x / px, b = t0 + (t1 - t0) * (x + 1) / px;
            int64_t i0 = (int64_t) std::floor (a * fps), i1 = (int64_t) std::ceil (b * fps);
            if (i1 <= i0) i1 = i0 + 1;
            i0 = std::max<int64_t> (0, i0); i1 = std::min (N, i1);
            auto& c = out[(size_t) x];
            double e = 0, bs[kLaneBands] {}; int n = 0; float pk = 0;
            for (int64_t i = i0; i < i1; ++i)
            {
                const auto& f = fr[(size_t) i];
                if (! f.valid) continue;
                const auto st = windowAt (fr, i);
                if (! st.ok) continue;
                ++n; pk = std::max (pk, f.peak); e += f.energy;
                for (int k = 0; k < kLaneBands; ++k) bs[k] += f.band[k];
                c.momentary = std::max (c.momentary, st.momentary);
                c.shortTerm = n == 1 ? st.shortTerm : std::max (c.shortTerm, st.shortTerm);
                c.psr = n == 1 ? st.psr : std::min (c.psr, st.psr);
            }
            if (n == 0) continue;
            c.valid = true;
            c.peakDb = gainToDb (pk);
            c.crest = c.peakDb - 10.0f * (float) std::log10 (std::max (1e-12, e / n));
            double tot = 0; for (double v : bs) tot += v;
            for (int k = 0; k < kLaneBands; ++k) c.bandShare[k] = tot > 1e-12 ? (float) (bs[k] / tot) : 0.0f;
        }
        return out;
    }

    LaneStats stats (const std::string& name, double t0, double t1, float psrTarget) const
    {
        LaneStats s;
        std::lock_guard<std::mutex> lk (m);
        auto it = lanes.find (name);
        if (it == lanes.end()) return s;
        const auto& fr = it->second.frames;
        const int64_t N = (int64_t) fr.size();
        const int64_t i0 = std::max<int64_t> (0, (int64_t) std::floor (t0 / kLaneHopSec));
        const int64_t i1 = std::min (N, (int64_t) std::ceil (t1 / kLaneHopSec));
        std::vector<float> psrs; std::vector<double> blocks;
        double e = 0, bs[kLaneBands] {}; float pk = 0; int n = 0;
        for (int64_t i = i0; i < i1; ++i)
        {
            const auto& f = fr[(size_t) i];
            if (! f.valid) continue;
            ++n; pk = std::max (pk, f.peak); e += f.energy;
            for (int k = 0; k < kLaneBands; ++k) bs[k] += f.band[k];
            const auto st = windowAt (fr, i);
            if (st.ok)
            {
                psrs.push_back (st.psr);
                s.maxShortTerm = std::max (s.maxShortTerm, st.shortTerm);
            }
            if (st.mOk) blocks.push_back (st.mEnergy);
        }
        if (n == 0) return s;
        s.valid = true;
        s.seconds = n * kLaneHopSec;
        s.peakDb = gainToDb (pk);
        s.crest = s.peakDb - 10.0f * (float) std::log10 (std::max (1e-12, e / n));
        double tot = 0; for (double v : bs) tot += v;
        for (int k = 0; k < kLaneBands; ++k) s.bandShare[k] = tot > 1e-12 ? (float) (bs[k] / tot) : 0.0f;
        // BS.1770 gating on the (overlapping) 400 ms blocks
        double sum = 0; int cnt = 0;
        for (double b : blocks) if (energyToLufs (b) > -70.0f) { sum += b; ++cnt; }
        if (cnt > 0)
        {
            const float rel = energyToLufs (sum / cnt) - 10.0f;
            double s2 = 0; int c2 = 0;
            for (double b : blocks) if (energyToLufs (b) > -70.0f && energyToLufs (b) > rel) { s2 += b; ++c2; }
            s.loudness = c2 > 0 ? energyToLufs (s2 / c2) : -100.0f;
        }
        if (! psrs.empty())
        {
            std::sort (psrs.begin(), psrs.end());
            s.psrMedian = psrs[psrs.size() / 2];
            s.psrMin = psrs.front();
            int at = 0; for (float p : psrs) at += p >= psrTarget ? 1 : 0;
            s.pctAtTarget = 100.0f * at / (float) psrs.size();
        }
        return s;
    }

    // Crest factor of a track's hits: frame peak over frame RMS (100 ms), median over the frames where the track is
    // within 12 dB of its loudest frame. Gaps between hits don't count, so it shows how hard the hits themselves have
    // been clipped or limited (an unprocessed kick or snare reads about 12-18 dB, a hard-clipped one 6-9).
    float hitCrest (const std::string& name) const
    {
        std::lock_guard<std::mutex> lk (m);
        auto it = lanes.find (name);
        if (it == lanes.end()) return -1;
        float maxE = 0;
        for (auto& f : it->second.frames) if (f.valid) maxE = std::max (maxE, f.energy);
        if (maxE <= 1e-10f) return -1;
        std::vector<float> c;
        for (auto& f : it->second.frames)
            if (f.valid && f.energy >= maxE * 0.063f && f.peak > 0) c.push_back (gainToDb (f.peak) - 10.0f * std::log10 (f.energy));
        if (c.size() < 5) return -1;
        std::nth_element (c.begin(), c.begin() + (long) c.size() / 2, c.end());
        return c[c.size() / 2];
    }

    // ---- before / after: a copy of the captured lanes to compare the next pass with ----
    void snapshot() { std::lock_guard<std::mutex> lk (m); before.clear(); for (auto& [k, l] : lanes) if (! l.isRef) before[k] = l; ++generation; }
    void clearSnapshot() { std::lock_guard<std::mutex> lk (m); before.clear(); ++generation; }
    bool hasSnapshot() const { std::lock_guard<std::mutex> lk (m); return ! before.empty(); }
    std::vector<LaneColumn> columnsBefore (const std::string& name, double t0, double t1, int px) const
    {
        LaneStore tmp;
        { std::lock_guard<std::mutex> lk (m); auto it = before.find (name); if (it == before.end()) return std::vector<LaneColumn> ((size_t) std::max (0, px)); tmp.lanes[name] = it->second; }
        return tmp.columns (name, t0, t1, px);
    }
    LaneStats statsBefore (const std::string& name, double t0, double t1, float psrTarget) const
    {
        LaneStore tmp;
        { std::lock_guard<std::mutex> lk (m); auto it = before.find (name); if (it == before.end()) return {}; tmp.lanes[name] = it->second; }
        return tmp.stats (name, t0, t1, psrTarget);
    }

    // ---- who makes up the main output ----
    LaneBreakdown breakdown (double t0, double t1, int px, LaneBreakdownMode mode, LaneLevel level) const
    {
        LaneBreakdown out;
        px = std::max (1, px);
        out.cols.resize ((size_t) px);
        out.needsMain = mode != LaneBreakdownMode::Contribution;
        std::lock_guard<std::mutex> lk (m);
        std::vector<const Lane*> part;
        const Lane* mainLane = nullptr;
        for (auto& [k, l] : lanes)
        {
            if (l.isRef) continue;
            if (l.isMain) { mainLane = &l; continue; }
            if (l.muted) continue;                       // never reaches the main output: owns none of its loudness, body or peaks
            if (l.stale) continue;                       // not in the Live set any more
            const bool use = level == LaneLevel::Tracks ? ! l.isGroup : (l.isGroup || l.parent.empty());
            if (use) part.push_back (&l);
        }
        for (auto* l : part) { out.names.push_back (l->name); out.colours.push_back (l->colour); }
        const size_t P = part.size();
        out.total.assign (P, 0.0f);
        for (auto& c : out.cols) c.share.assign (P, 0.0f);
        if (P == 0 || t1 <= t0) return out;
        if (out.needsMain && mainLane == nullptr) return out;

        const int64_t i0 = std::max<int64_t> (0, (int64_t) std::floor (t0 / kLaneHopSec));
        const int64_t i1 = std::min<int64_t> (kLaneMaxFrames, (int64_t) std::ceil (t1 / kLaneHopSec));
        if (i1 <= i0) return out;
        // hits on the main output: a frame within 1 dB of the loudest peak in the surrounding 3 s; between the hits:
        // more than 3 dB below it
        std::vector<int8_t> kind ((size_t) (i1 - i0), 0);   // 1 = hit, -1 = between hits, 0 = neither / not captured
        if (mainLane != nullptr)
        {
            const auto& mf = mainLane->frames;
            const int64_t M = (int64_t) mf.size();
            for (int64_t i = i0; i < i1; ++i)
            {
                if (i >= M || ! mf[(size_t) i].valid || mf[(size_t) i].peak <= 0) continue;
                float wmax = 0;
                for (int64_t k = std::max<int64_t> (0, i - 15); k <= std::min (M - 1, i + 15); ++k) if (mf[(size_t) k].valid) wmax = std::max (wmax, mf[(size_t) k].peak);
                const float r = mf[(size_t) i].peak / std::max (1e-9f, wmax);
                kind[(size_t) (i - i0)] = r >= 0.891f ? 1 : (r < 0.708f ? -1 : 0);
            }
        }
        std::vector<double> tot (P, 0.0), acc (P);
        for (int x = 0; x < px; ++x)
        {
            const double a = t0 + (t1 - t0) * x / px, b = t0 + (t1 - t0) * (x + 1) / px;
            int64_t c0 = std::max (i0, (int64_t) std::floor (a / kLaneHopSec)), c1 = std::min (i1, (int64_t) std::ceil (b / kLaneHopSec));
            if (c1 <= c0) c1 = std::min (i1, c0 + 1);
            std::fill (acc.begin(), acc.end(), 0.0);
            double sum = 0;
            for (int64_t i = c0; i < c1; ++i)
            {
                const int8_t k = kind[(size_t) (i - i0)];
                if (mode == LaneBreakdownMode::Body && k != -1) continue;
                if (mode == LaneBreakdownMode::Peaks && k != 1) continue;
                if (mode == LaneBreakdownMode::Peaks)
                {
                    int best = -1; float bp = 0;
                    for (size_t p = 0; p < P; ++p)
                    {
                        const auto& fr = part[p]->frames;
                        if ((size_t) i < fr.size() && fr[(size_t) i].valid && fr[(size_t) i].peak > bp) { bp = fr[(size_t) i].peak; best = (int) p; }
                    }
                    if (best >= 0) { acc[(size_t) best] += 1; sum += 1; tot[(size_t) best] += 1; ++out.framesUsed; }
                }
                else
                {
                    bool any = false;
                    for (size_t p = 0; p < P; ++p)
                    {
                        const auto& fr = part[p]->frames;
                        if ((size_t) i < fr.size() && fr[(size_t) i].valid) { acc[p] += fr[(size_t) i].energyK; sum += fr[(size_t) i].energyK; tot[p] += fr[(size_t) i].energyK; any = true; }
                    }
                    out.framesUsed += any ? 1 : 0;
                }
            }
            if (sum <= 0) continue;
            auto& c = out.cols[(size_t) x];
            c.valid = true;
            for (size_t p = 0; p < P; ++p) c.share[p] = (float) (acc[p] / sum);
        }
        double all = 0; for (double v : tot) all += v;
        if (all > 0) for (size_t p = 0; p < P; ++p) out.total[p] = (float) (tot[p] / all);
        return out;
    }

    // start (seconds) of the loudest stretch of the given length on a lane, by mean K-weighted energy; -1 if none
    double loudestStretch (const std::string& name, double lengthSec) const
    {
        std::lock_guard<std::mutex> lk (m);
        auto it = lanes.find (name);
        if (it == lanes.end()) return -1;
        const auto& fr = it->second.frames;
        const int64_t N = (int64_t) fr.size(), W = std::max<int64_t> (1, (int64_t) std::llround (lengthSec / kLaneHopSec));
        if (N < W) return -1;
        double e = 0; int n = 0;
        for (int64_t i = 0; i < W; ++i) if (fr[(size_t) i].valid) { e += fr[(size_t) i].energyK; ++n; }
        double best = n > W / 2 ? e / n : -1; int64_t at = 0;
        for (int64_t i = W; i < N; ++i)
        {
            if (fr[(size_t) i].valid) { e += fr[(size_t) i].energyK; ++n; }
            if (fr[(size_t) (i - W)].valid) { e -= fr[(size_t) (i - W)].energyK; --n; }
            if (n > W / 2 && e / n > best) { best = e / n; at = i - W + 1; }
        }
        return best < 0 ? -1 : at * kLaneHopSec;
    }

    // Like loudestStretch, but only counts moments where at least one of `others` was captured too - so the stretch
    // is one that the track lanes actually cover (the main lane keeps frames from earlier plays, before sends existed).
    double loudestStretchCovered (const std::string& name, double lengthSec, const std::vector<std::string>& others) const
    {
        std::lock_guard<std::mutex> lk (m);
        auto it = lanes.find (name);
        if (it == lanes.end()) return -1;
        const auto& fr = it->second.frames;
        const int64_t N = (int64_t) fr.size(), W = std::max<int64_t> (1, (int64_t) std::llround (lengthSec / kLaneHopSec));
        if (N < W) return -1;
        std::vector<char> ok ((size_t) N, 0);
        for (auto& o : others)
        {
            auto jt = lanes.find (o);
            if (jt == lanes.end()) continue;
            const auto& g = jt->second.frames;
            for (int64_t i = 0; i < N && i < (int64_t) g.size(); ++i) if (g[(size_t) i].valid && fr[(size_t) i].valid) ok[(size_t) i] = 1;
        }
        double e = 0; int n = 0; double best = -1; int64_t at = 0;
        for (int64_t i = 0; i < N; ++i)
        {
            if (ok[(size_t) i]) { e += fr[(size_t) i].energyK; ++n; }
            if (i >= W && ok[(size_t) (i - W)]) { e -= fr[(size_t) (i - W)].energyK; --n; }
            if (i >= W - 1 && n > W / 2 && e / n > best) { best = e / n; at = i - W + 1; }
        }
        return best < 0 ? -1 : at * kLaneHopSec;
    }

    // ---- persistence (simple binary, little-endian floats) ----
    std::string serialise() const
    {
        std::lock_guard<std::mutex> lk (m);
        std::string out;
        auto put = [&out] (const void* p, size_t n) { out.append ((const char*) p, n); };
        const uint32_t magic = 0x524C4E33;   // "RLN3": lanes, then the before snapshot
        put (&magic, 4);
        for (const auto* set : { &lanes, &before })
        {
        uint32_t count = 0; for (auto& [k, l] : *set) count += l.isRef ? 0 : 1;
        put (&count, 4);
        for (auto& [k, l] : *set)
        {
            if (l.isRef) continue;
            const uint32_t nl = (uint32_t) l.name.size(), nf = (uint32_t) l.frames.size(), np = (uint32_t) l.parent.size();
            const uint8_t flags = (uint8_t) ((l.isMain ? 1 : 0) | (l.isGroup ? 2 : 0));
            put (&nl, 4); put (l.name.data(), nl); put (&l.colour, 4); put (&flags, 1);
            put (&np, 4); put (l.parent.data(), np); put (&nf, 4);
            for (auto& f : l.frames)
            {
                const uint8_t v = f.valid ? 1 : 0;
                put (&v, 1);
                if (v) { put (&f.peak, 4); put (&f.energyK, 4); put (&f.energy, 4); put (f.band, 4 * kLaneBands); }
            }
        }
        }
        return out;
    }

    bool deserialise (const std::string& in)
    {
        size_t p = 0;
        auto get = [&] (void* d, size_t n) { if (p + n > in.size()) return false; std::memcpy (d, in.data() + p, n); p += n; return true; };
        uint32_t magic = 0;
        if (! get (&magic, 4) || magic < 0x524C4E31 || magic > 0x524C4E33) return false;
        const bool v2 = magic >= 0x524C4E32;
        auto readBlock = [&] (std::map<std::string, Lane>& loaded)
        {
            uint32_t count = 0;
            if (! get (&count, 4) || count > 4096) return false;
            for (uint32_t i = 0; i < count; ++i)
            {
                Lane l; uint32_t nl = 0, nf = 0; uint8_t main = 0;
                if (! get (&nl, 4) || nl > 4096) return false;
                l.name.resize (nl);
                if (! get (l.name.data(), nl) || ! get (&l.colour, 4) || ! get (&main, 1)) return false;
                if (v2)
                {
                    uint32_t np = 0;
                    if (! get (&np, 4) || np > 4096) return false;
                    l.parent.resize (np);
                    if (! get (l.parent.data(), np)) return false;
                }
                if (! get (&nf, 4) || nf > (uint32_t) kLaneMaxFrames) return false;
                l.isMain = (main & 1) != 0; l.isGroup = (main & 2) != 0;
                l.frames.resize (nf);
                for (auto& f : l.frames)
                {
                    uint8_t v = 0;
                    if (! get (&v, 1)) return false;
                    if (v && ! (get (&f.peak, 4) && get (&f.energyK, 4) && get (&f.energy, 4) && get (f.band, 4 * kLaneBands))) return false;
                    f.valid = v != 0;
                }
                loaded[l.name] = std::move (l);
            }
            return true;
        };
        std::map<std::string, Lane> loaded, loadedBefore;
        if (! readBlock (loaded)) return false;
        if (magic == 0x524C4E33 && ! readBlock (loadedBefore)) return false;
        std::lock_guard<std::mutex> lk (m);
        for (auto& [k, l] : lanes) if (l.isRef) loaded[k] = std::move (l);   // keep references already computed
        lanes = std::move (loaded); before = std::move (loadedBefore); ++generation;
        return true;
    }

private:
    struct Win { bool ok = false, mOk = false; float momentary = -100, shortTerm = -100, psr = 0; double mEnergy = 0; };

    // momentary (400 ms = 4 frames) and short-term (3 s = 30 frames) loudness ending at frame i, PSR against the
    // highest peak in the same 3 s (as RefDeck's live meter does). Needs most of the window captured.
    static Win windowAt (const std::vector<LaneFrame>& fr, int64_t i)
    {
        Win w;
        double eM = 0, eS = 0; int nM = 0, nS = 0; float pk = 0;
        for (int64_t k = i; k > i - 30 && k >= 0; --k)
        {
            const auto& f = fr[(size_t) k];
            if (! f.valid) continue;
            eS += f.energyK; ++nS; pk = std::max (pk, f.peak);
            if (k > i - 4) { eM += f.energyK; ++nM; }
        }
        if (nM >= 3) { w.mOk = true; w.mEnergy = eM / nM; w.momentary = energyToLufs (w.mEnergy); }
        // silence (a track between its hits, a muted part): no loudness to speak of, so no PSR either
        if (nS >= 20 && energyToLufs (eS / nS) > -70.0f && gainToDb (pk) > -80.0f)
        {
            w.ok = true;
            w.shortTerm = energyToLufs (eS / nS);
            w.psr = gainToDb (pk) - w.shortTerm;
            if (! w.mOk) w.momentary = w.shortTerm;
        }
        return w;
    }

    mutable std::mutex m;
    std::map<std::string, Lane> lanes, before;
    uint64_t generation = 0;
};

} // namespace refdeck
