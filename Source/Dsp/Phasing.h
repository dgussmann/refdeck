#pragma once
// Track-against-track phase analysis (the Phasing page).
//
// The Stereo Correlation page compares the left and right channels of the finished mix, so it only sees phase
// problems inside one stereo sound. When two separate, centred tracks cancel each other (kick against sub, two
// layers of the same snare) left and right drop together and correlation stays at +1 - the only symptom is lost
// level. This analyser gets each track separately (from RefDeck Send instances), lines them up by song position
// and measures, per pair of tracks and per octave band:
//   - how much the pair gains or loses when summed, compared with their separate energies
//     (0 dB = unrelated, +3..+6 dB = adding up in phase, negative = cancelling);
//   - whether the two tracks carry the same sound (high coherence), and if so its time offset and polarity.

#include "Profile.h"
#include "Report.h"
#include <array>
#include <map>
#include <set>

namespace refdeck
{

// Who should own the low end when two tracks cancel there: 2 = sub / 808, 1 = kick, 0 = anything else
inline int phaseRole (std::string n)
{
    for (auto& c : n) c = (char) std::tolower ((unsigned char) c);
    for (const char* k : { "sub", "808" }) if (n.find (k) != std::string::npos) return 2;
    for (const char* k : { "kick", "kik", "bd " }) if (n.find (k) != std::string::npos) return 1;
    return 0;
}

struct PhaseTrack
{
    uint64_t    id = 0;        // stable per RefDeck Send instance
    std::string name;
    double      gainDb = 0.0;  // the track's fader, when the setup script reports it
};

struct PhaseDocOptions
{
    double bpm = 0; int timeSigNum = 4, timeSigDen = 4;
    int sendsConnected = 0;
    bool volumesKnown = false;
    // Live's group structure (track name -> its group, "" at the top) from the setup script. When a group has a RefDeck Send
    // of its own, a track inside it is compared with tracks outside it through the group's output - after the group's EQ,
    // filters and dynamics - because that is what reaches the master. Tracks inside the same group are still compared directly.
    std::map<std::string, std::string> parentOf;
    int groupsMeasured = 0, groupsTotal = 0;
};

// Should the pair (a, b) be judged? No when one sits inside the other (a group is its tracks' sum), and no when either one
// sits inside a group that is measured itself, below the level the two share: that group's pair stands for it.
inline bool phasePairJudged (const std::string& a, const std::string& b, const std::map<std::string, std::string>& parentOf,
                             const std::set<std::string>& measured)
{
    auto chain = [&] (const std::string& n)
    {
        std::vector<std::string> c;
        auto it = parentOf.find (n);
        for (int guard = 0; it != parentOf.end() && ! it->second.empty() && guard < 32; ++guard) { c.push_back (it->second); it = parentOf.find (it->second); }
        return c;   // nearest group first
    };
    const auto ca = chain (a), cb = chain (b);
    if (std::find (ca.begin(), ca.end(), b) != ca.end() || std::find (cb.begin(), cb.end(), a) != cb.end()) return false;
    auto below = [&] (const std::vector<std::string>& mine, const std::vector<std::string>& other)
    {
        for (auto& g : mine)
        {
            if (std::find (other.begin(), other.end(), g) != other.end()) return false;   // reached the shared group
            if (measured.count (g)) return true;                                          // a measured group stands in
        }
        return false;
    };
    return ! below (ca, cb) && ! below (cb, ca);
}

class PhaseAnalyser
{
public:
    static constexpr int kBands = 9;   // octaves 31 Hz .. 8 kHz

    void prepare (double sampleRate)
    {
        fs = sampleRate > 0 ? sampleRate : 48000.0;
        order = fs > 60000.0 ? 13 : 12;
        N = 1 << order;
        fft = std::make_unique<SimpleFft> (order);
        window.resize ((size_t) N);
        for (int i = 0; i < N; ++i) window[(size_t) i] = 0.5 - 0.5 * std::cos (2.0 * M_PI * i / (N - 1));
        const double centres[kBands] = { 31.25, 62.5, 125, 250, 500, 1000, 2000, 4000, 8000 };
        for (int b = 0; b < kBands; ++b)
        {
            centre[b] = centres[b];
            binLo[b] = std::max (1, (int) std::floor (centres[b] / std::sqrt (2.0) * N / fs));
            binHi[b] = std::min (N / 2, (int) std::ceil (centres[b] * std::sqrt (2.0) * N / fs));
        }
        broadLo = std::max (1, (int) (88.0 * N / fs));
        broadHi = std::min (N / 2, (int) (11300.0 * N / fs));
        maxLag = (int) (0.030 * fs);
        reset();
    }

    void reset() { pairs.clear(); names.clear(); frames = 0; seconds = 0; }

    int frameSize() const { return N; }
    int hop() const { return N / 2; }
    double sampleRate() const { return fs; }
    double analysedSeconds() const { return seconds; }
    int trackCount() const { return (int) names.size(); }

    // One analysis frame: blocks[i] holds frameSize() samples of tracks[i], all starting at the same song position.
    void addFrame (double songSeconds, const std::vector<PhaseTrack>& tracks, const std::vector<const float*>& blocks)
    {
        const size_t T = std::min (tracks.size(), blocks.size());
        ++frames; seconds += (double) hop() / fs;
        const double tMid = songSeconds + 0.5 * N / fs;   // where in the song this window sits (its middle)
        const int nb = N / 2 + 1;
        re.assign (T, std::vector<double> ((size_t) nb)); im.assign (T, std::vector<double> ((size_t) nb));
        std::vector<std::array<double, kBands>> E (T);
        std::vector<double> EB (T, 0.0);
        std::vector<double> tr ((size_t) N), ti ((size_t) N);
        for (size_t i = 0; i < T; ++i)
        {
            names[tracks[i].id] = tracks[i].name;
            const double g = std::pow (10.0, tracks[i].gainDb / 20.0);
            for (int k = 0; k < N; ++k) { tr[(size_t) k] = blocks[i][k] * window[(size_t) k] * g; ti[(size_t) k] = 0; }
            fft->perform (tr.data(), ti.data());
            for (int k = 0; k < nb; ++k) { re[i][(size_t) k] = tr[(size_t) k]; im[i][(size_t) k] = ti[(size_t) k]; }
            for (int b = 0; b < kBands; ++b)
            {
                double e = 0; for (int k = binLo[b]; k <= binHi[b]; ++k) e += re[i][(size_t) k] * re[i][(size_t) k] + im[i][(size_t) k] * im[i][(size_t) k];
                E[i][(size_t) b] = e;
            }
            for (int k = broadLo; k <= broadHi; ++k) EB[i] += re[i][(size_t) k] * re[i][(size_t) k] + im[i][(size_t) k] * im[i][(size_t) k];
        }
        // a band counts as present on a track when it is above the noise floor and within 20 dB of the loudest track there
        const double floorE = 1e-9 * N;
        for (int b = 0; b < kBands; ++b)
        {
            double maxE = 0; for (size_t i = 0; i < T; ++i) maxE = std::max (maxE, E[i][(size_t) b]);
            for (size_t i = 0; i < T; ++i)
            {
                if (E[i][(size_t) b] < floorE || E[i][(size_t) b] < maxE * 0.01) continue;
                for (size_t j = i + 1; j < T; ++j)
                {
                    if (E[j][(size_t) b] < floorE || E[j][(size_t) b] < maxE * 0.01) continue;
                    double C = 0;
                    for (int k = binLo[b]; k <= binHi[b]; ++k) C += re[i][(size_t) k] * re[j][(size_t) k] + im[i][(size_t) k] * im[j][(size_t) k];
                    const double ea = E[i][(size_t) b], eb = E[j][(size_t) b], sep = ea + eb, sum = std::max (sep + 2 * C, sep * 1e-6);
                    const double lossDb = 10.0 * std::log10 (sum / sep);
                    auto& ps = pair (tracks[i].id, tracks[j].id);
                    auto& st = ps.band[(size_t) b];
                    ++st.both; st.sep += sep; st.sum += sum;
                    if (lossDb < -2.0) { ++st.cancel; st.cSep += sep; st.cSum += sum; if (st.times.size() < 20000) st.times.push_back (tMid); }
                    else if (lossDb > 3.0) { ++st.stack; st.sSep += sep; st.sSum += sum; if (st.sTimes.size() < 20000) st.sTimes.push_back (tMid); }
                }
            }
        }
        // same sound on two tracks: broadband coherence, then offset and polarity from the phase-only cross-correlation
        for (size_t i = 0; i < T; ++i)
            for (size_t j = i + 1; j < T; ++j)
            {
                if (EB[i] < floorE * 4 || EB[j] < floorE * 4) continue;
                const double ratio = EB[i] / EB[j];
                if (ratio > 16.0 || ratio < 1.0 / 16.0) continue;     // within 12 dB of each other
                auto& ps = pair (tracks[i].id, tracks[j].id);
                ++ps.bothBroad;
                // magnitude-squared-like coherence for this frame (1 = one is a delayed/scaled copy of the other)
                double num = 0;
                for (int k = broadLo; k <= broadHi; ++k)
                {
                    const double xr = re[i][(size_t) k] * re[j][(size_t) k] + im[i][(size_t) k] * im[j][(size_t) k];
                    const double xi = im[i][(size_t) k] * re[j][(size_t) k] - re[i][(size_t) k] * im[j][(size_t) k];
                    num += std::sqrt (xr * xr + xi * xi);
                }
                const double coh = num / std::sqrt (EB[i] * EB[j]);
                if (coh < 0.85) continue;
                // phase transform: whiten the cross spectrum, back to time, find the peak lag
                std::fill (tr.begin(), tr.end(), 0.0); std::fill (ti.begin(), ti.end(), 0.0);
                for (int k = broadLo; k <= broadHi; ++k)
                {
                    const double xr = re[i][(size_t) k] * re[j][(size_t) k] + im[i][(size_t) k] * im[j][(size_t) k];
                    const double xi = im[i][(size_t) k] * re[j][(size_t) k] - re[i][(size_t) k] * im[j][(size_t) k];
                    const double m = std::sqrt (xr * xr + xi * xi) + 1e-30;
                    tr[(size_t) k] = xr / m; ti[(size_t) k] = -xi / m;             // conjugate: inverse via forward transform
                    tr[(size_t) (N - k)] = xr / m; ti[(size_t) (N - k)] = xi / m;
                }
                fft->perform (tr.data(), ti.data());                                // = N * conj(ifft) ; real part is what we need
                int best = 0; double bestAbs = -1, bestVal = 0;
                for (int k = -maxLag; k <= maxLag; ++k)
                {
                    const double v = tr[(size_t) ((k + N) % N)];
                    if (std::abs (v) > bestAbs) { bestAbs = std::abs (v); bestVal = v; best = k; }
                }
                // a delayed copy gives a sharp peak near 1; unrelated sounds with similar spectra stay near 0
                const double peak = bestAbs / (2.0 * (broadHi - broadLo + 1));
                if (peak < 0.3) continue;
                ++ps.dbl;
                if (ps.dblTimes.size() < 20000) ps.dblTimes.push_back (tMid);
                if (ps.lags.size() < 4000) ps.lags.push_back ((float) (best * 1000.0 / fs));
                if (bestVal < 0) ++ps.inverted;
            }
    }

    // the page; `findings` (optional) receives the main problems for the mix report's summary and recommendations
    Document document (const PhaseDocOptions& opt, std::vector<ReportFinding>* findings = nullptr) const;

private:
    struct BandStat
    {
        int both = 0, cancel = 0, stack = 0;
        double sep = 0, sum = 0, cSep = 0, cSum = 0, sSep = 0, sSum = 0;
        std::vector<double> times, sTimes;
    };
    struct PairStat
    {
        uint64_t a = 0, b = 0;
        std::array<BandStat, kBands> band;
        int bothBroad = 0, dbl = 0, inverted = 0;
        std::vector<float> lags;
        std::vector<double> dblTimes;
    };
    PairStat& pair (uint64_t a, uint64_t b)
    {
        const auto key = std::make_pair (std::min (a, b), std::max (a, b));
        auto& p = pairs[key];
        p.a = key.first; p.b = key.second;
        return p;
    }

    double fs = 48000; int order = 12, N = 4096, broadLo = 1, broadHi = 1, maxLag = 1;
    std::unique_ptr<SimpleFft> fft;
    std::vector<double> window;
    double centre[kBands] {}; int binLo[kBands] {}, binHi[kBands] {};
    std::vector<std::vector<double>> re, im;
    std::map<std::pair<uint64_t, uint64_t>, PairStat> pairs;
    std::map<uint64_t, std::string> names;
    long frames = 0; double seconds = 0;
};

inline Document PhaseAnalyser::document (const PhaseDocOptions& opt, std::vector<ReportFinding>* findings) const
{
    using namespace reportdetail;
    Document d;
    auto nameOf = [&] (uint64_t id) { auto it = names.find (id); return it != names.end() && ! it->second.empty() ? it->second : std::string ("(unnamed track)"); };
    Locator loc; loc.host = true; loc.bpm = opt.bpm; loc.num = opt.timeSigNum; loc.den = opt.timeSigDen;
    const double winSec = (double) N / fs;
    auto bandName = [&] (int b) { return hz (centre[b]) + " (" + octaveInfo (centre[b]).name + ")"; };
    auto ratioDb = [] (double sum, double sep) { return sep > 0 ? 10.0 * std::log10 (std::max (sum, 1e-30) / sep) : 0.0; };

    d.title = "Track phasing"; d.title1 ("Track phasing");
    d.para ("Compares your tracks with each other, using a RefDeck Send on each track. " +
            std::to_string (opt.sendsConnected) + (opt.sendsConnected == 1 ? " send is" : " sends are") + " connected; " +
            std::to_string ((int) names.size()) + " tracks measured over " + time (seconds) + " of playback.");
    if (opt.groupsTotal > 0)
        d.small (opt.groupsMeasured > 0
            ? std::to_string (opt.groupsMeasured) + " of " + std::to_string (opt.groupsTotal) + " groups have a RefDeck Send: a track inside one of them is compared with "
              "tracks outside it through the group's output, after the group's EQ and processing - what actually reaches the master."
              + (opt.groupsMeasured < opt.groupsTotal ? " Tracks in the other groups are compared before their group's processing." : "")
            : "Tracks are compared before their group's processing (EQ, filters, compression on the group bus), so a clash a group already fixes still shows here. "
              "To compare through the groups: tick Include groups, then press Add sends to tracks.");
    if (frames < 20 || names.size() < 2)
    {
        d.para (names.size() < 2 ? "Put RefDeck Send on at least two tracks (Add sends to tracks does it for you in Live), then play the song."
                                 : "Play more of the song - a few seconds are needed before pairs can be judged.");
        return d;
    }

    // ---- tracks cancelling each other ----
    struct Row { double score; std::vector<std::string> cells; ReportFinding rf; };
    std::vector<Row> cancelRows, stackRows, doubleRows;
    std::vector<std::pair<uint64_t, uint64_t>> doubled;
    std::set<std::string> measured;
    for (const auto& [id, n] : names) measured.insert (n);
    for (const auto& [key, ps] : pairs)
    {
        if (! opt.parentOf.empty())
        {
            auto na = names.find (key.first), nb = names.find (key.second);
            if (na != names.end() && nb != names.end() && ! phasePairJudged (na->second, nb->second, opt.parentOf, measured)) continue;
        }
        // doubled sound first: it explains both cancelling and stacking
        const bool isDouble = ps.bothBroad >= 20 && ps.dbl >= 20 && ps.dbl >= 0.3 * ps.bothBroad;
        if (isDouble)
        {
            std::vector<float> l (ps.lags); std::sort (l.begin(), l.end());
            const double lag = l[l.size() / 2];
            const bool inv = ps.inverted > ps.dbl / 2;
            const std::string A = nameOf (ps.a), B = nameOf (ps.b);
            const double al = std::abs (lag);
            std::string offset = al < 0.05 ? "none" : f (al, al < 1 ? 2 : 1) + " ms (" + (lag > 0 ? A : B) + " later)";
            std::string effect, fix;
            if (inv && al < 0.05) { effect = "Opposite polarity: they cancel"; fix = "Flip the polarity of one (Utility: both phase buttons), or remove one if it is a copy."; }
            else if (al < 0.05) { effect = "Same sound doubled in phase: about +6 dB of peak with no new tone"; fix = "Keep one. If you want both, make the second one different (high-pass it, a different sample) and turn it 6-10 dB down."; }
            else
            {
                effect = std::string (inv ? "Opposite polarity and offset: " : "") + "comb filtering - notches every " + hz (1000.0 / al) + " or so";
                fix = "Keep one, or line them up: delay " + (lag > 0 ? B : A) + " by " + f (al, al < 1 ? 2 : 1) + " ms (Track Delay)" + (inv ? " and flip one's polarity" : "") + ", then set different levels.";
            }
            const double share = (double) ps.dbl / std::max (1, ps.bothBroad);
            const auto w = loc.describe (ps.dblTimes, winSec, 3);
            ReportFinding rf;
            rf.area = "Track phasing";
            rf.priority = (inv || al < 0.05) ? 0 : 1;   // a doubled or inverted copy changes peaks / cancels outright; an offset copy comb-filters
            rf.finding = A + " and " + B + " carry the same sound" + (al < 0.05 ? std::string (inv ? " in opposite polarity, so they cancel" : " in phase, adding about 6 dB of peak and no new tone")
                                                                              : " " + f (al, al < 1 ? 2 : 1) + " ms apart, which comb-filters it") + " (" + pct (share) + " of the time both play).";
            if (! w.empty()) rf.finding += " Heard " + Locator::at (w) + ".";
            rf.action = fix;
            rf.whereIssue = "Same sound on two tracks: " + A + " + " + B; rf.whereBars = w.bars; rf.whereTimes = w.times;
            doubleRows.push_back ({ share * 10.0, { A + " + " + B, offset, inv ? "Opposite" : "Same", effect + " (" + pct (share) + " of the time both play).",
                                                    w.empty() ? "-" : (w.bars.empty() ? w.times : w.bars), fix }, rf });
            doubled.push_back (key);
        }
        // flagged bands per pair, neighbouring bands merged into one row
        struct Flag { int b; double share, db; };
        std::vector<Flag> cf, sf;
        for (int b = 0; b < kBands; ++b)
        {
            const auto& st = ps.band[(size_t) b];
            if (st.both < 40 || isDouble) continue;            // about 2 s together; doubles are explained above
            const double cShare = (double) st.cancel / st.both, sShare = (double) st.stack / st.both;
            const double cLoss = ratioDb (st.cSum, st.cSep), sGain = ratioDb (st.sSum, st.sSep);
            if (cShare >= 0.15 && cLoss <= -2.5) cf.push_back ({ b, cShare, cLoss });
            else if (sShare >= 0.3 && sGain >= 3.5) sf.push_back ({ b, sShare, sGain });
        }
        const std::string A = nameOf (ps.a), B = nameOf (ps.b);
        auto groups = [] (const std::vector<Flag>& v)
        {
            std::vector<std::vector<Flag>> g;
            for (auto& x : v) { if (g.empty() || g.back().back().b + 1 != x.b) g.push_back ({}); g.back().push_back (x); }
            return g;
        };
        auto rangeName = [&] (const std::vector<Flag>& g)
        {
            const int lo = g.front().b, hi = g.back().b;
            return lo == hi ? bandName (lo) : hz (centre[lo]) + " to " + hz (centre[hi]) + " (" + octaveInfo (centre[lo]).name + " to " + octaveInfo (centre[hi]).name + ")";
        };
        for (auto& g : groups (cf))
        {
            double worst = 0, share = 0; std::vector<double> times;
            for (auto& x : g) { worst = std::min (worst, x.db); share = std::max (share, x.share); const auto& tt = ps.band[(size_t) x.b].times; times.insert (times.end(), tt.begin(), tt.end()); }
            const auto w = loc.describe (times, winSec, 3);
            const double fc = centre[g.front().b];
            // in the low end, one track should own the range: a sub keeps it over anything else, a kick over a bass
            std::string keep = A, give = B;
            if (phaseRole (B) > phaseRole (A)) std::swap (keep, give);
            const double cut = std::clamp (std::round (centre[g.back().b] * 1.6 / 10.0) * 10.0, 60.0, 120.0);   // just above the cancelling range, never into the bass body
            const bool clearOwner = phaseRole (A) != phaseRole (B);
            const bool kickVsSub = std::min (phaseRole (A), phaseRole (B)) == 1 && std::max (phaseRole (A), phaseRole (B)) == 2;
            const std::string kickN = phaseRole (A) == 1 ? A : B, subN = phaseRole (A) == 2 ? A : B;
            std::string fix = fc < 180 && kickVsSub
                ? "A kick and a sub always share the bottom octave; the job is to take turns, not to cut either one's fundamental. Duck " + subN + " under " + kickN
                  + " with a sidechain compressor or volume shaper (3-6 dB, fast attack, release of about 50-100 ms) so each hit owns its moment, and high-pass "
                  + kickN + " gently below its fundamental (about 30-35 Hz, 12-24 dB/oct) so its tail doesn't hum under the sub. Tuning the kick to the song's key "
                  "(or to the sub's root note) makes the two reinforce rather than cancel. A polarity flip only helps when the cancellation is the same on every hit."
                : fc < 180
                ? std::string (clearOwner ? "Let " + keep + " own this range" : "Let one of them own this range (here " + keep + ")")
                  + ": high-pass " + give + " with a steep low cut (about 48 dB/oct) at about " + hz (cut) + ", so only " + keep + " carries it. "
                  "If " + give + " needs some of its low end, duck just its lows under " + keep + " instead (a dynamic EQ or multiband band below about " + hz (cut)
                  + ", side-chained from " + keep + ", 3-6 dB, fast release). A polarity flip or a small time shift only helps when the cancellation is the same on "
                  "every note; when it comes and goes with the notes, as it usually does, they don't hold."
                : "Usually overlapping layers: nudge one by a few milliseconds (Track Delay), try flipping its polarity, or cut this range by 2-4 dB on the less important one so only one owns it.";
            ReportFinding rf;
            rf.area = "Track phasing";
            rf.priority = fc < 180 ? (worst <= -4.0 && share >= 0.25 ? 0 : 1) : 2;
            rf.finding = A + " and " + B + " cancel each other in the " + rangeName (g) + " range: " + f (worst, 1, true) + " dB when summed, " + pct (share) + " of the time both play" +
                         (fc < 180 ? std::string (" - lost weight and punch") : std::string (" - a hollow, phasey sound")) + ".";
            if (! w.empty()) rf.finding += " Heard " + Locator::at (w) + ".";
            rf.action = fix;
            rf.whereIssue = "Cancelling: " + A + " + " + B + ", " + rangeName (g); rf.whereBars = w.bars; rf.whereTimes = w.times;
            cancelRows.push_back ({ share * -worst * (fc < 180 ? 2.0 : 1.0),
                { A + " + " + B, rangeName (g), f (worst, 1, true) + " dB", pct (share) + " of the time both play", w.empty() ? "-" : (w.bars.empty() ? w.times : w.bars), fix }, rf });
        }
        for (auto& g : groups (sf))
        {
            double gain = 0, share = 0; std::vector<double> times;
            for (auto& x : g) { gain = std::max (gain, x.db); share = std::max (share, x.share); const auto& tt = ps.band[(size_t) x.b].sTimes; times.insert (times.end(), tt.begin(), tt.end()); }
            const auto w = loc.describe (times, winSec, 3);
            const std::string fix = "They hit the same range in phase, so their peaks add up and feed the limiter. Turn the less important one down, carve this range out of it, or move its hits off the other's.";
            ReportFinding rf;
            rf.area = "Track phasing"; rf.priority = 2;
            rf.finding = A + " and " + B + " stack up in phase in the " + rangeName (g) + " range (" + f (gain, 1, true) + " dB when summed, " + pct (share) + " of the time both play).";
            if (! w.empty()) rf.finding += " Heard " + Locator::at (w) + ".";
            rf.action = fix;
            rf.whereIssue = "Stacking: " + A + " + " + B + ", " + rangeName (g); rf.whereBars = w.bars; rf.whereTimes = w.times;
            stackRows.push_back ({ share * gain, { A + " + " + B, rangeName (g), f (gain, 1, true) + " dB", pct (share) + " of the time both play",
                w.empty() ? "-" : (w.bars.empty() ? w.times : w.bars), fix }, rf });
        }
    }
    auto sortTop = [] (std::vector<Row>& v, size_t n) { std::sort (v.begin(), v.end(), [] (const Row& x, const Row& y) { return x.score > y.score; }); if (v.size() > n) v.resize (n); };
    sortTop (cancelRows, 15); sortTop (stackRows, 10); sortTop (doubleRows, 10);
    if (findings)   // the strongest few go into the mix report's recommendations; the full lists stay on this page
    {
        findings->clear();
        for (size_t i = 0; i < std::min<size_t> (doubleRows.size(), 5); ++i) findings->push_back (doubleRows[i].rf);
        for (size_t i = 0; i < std::min<size_t> (cancelRows.size(), 5); ++i) findings->push_back (cancelRows[i].rf);
        for (size_t i = 0; i < std::min<size_t> (stackRows.size(), 3); ++i) findings->push_back (stackRows[i].rf);
    }

    if (cancelRows.empty() && doubleRows.empty() && stackRows.empty())
        d.para ("No pair of tracks noticeably cancels, doubles or stacks up. Nothing to fix here.");
    if (! doubleRows.empty())
    {
        d.h1 ("Same sound on two tracks");
        d.para ("These pairs carry the same sound (for example the same sample on two tracks). Copies in phase double the peaks without adding tone; copies with a small offset or opposite polarity cancel parts of the spectrum.");
        auto& t = d.table ({ "Tracks", "Offset", "Polarity", "Effect", "Where", "What to do" }, { 2.0f, 1.5f, 0.9f, 2.4f, 1.6f, 3.0f });
        for (auto& r : doubleRows) { t.rows.push_back (r.cells); t.rowStyle.push_back (0); }
    }
    if (! cancelRows.empty())
    {
        d.h1 ("Tracks cancelling each other");
        d.para ("When both tracks play in this range, their sum is quieter than the two would be on their own. Below about 180 Hz this costs weight and punch; higher up it sounds hollow or phasey.");
        auto& t = d.table ({ "Tracks", "Range", "Lost when summed", "How often", "Where", "What to do" }, { 2.2f, 1.6f, 1.1f, 1.4f, 1.6f, 3.6f });
        for (auto& r : cancelRows) { t.rows.push_back (r.cells); t.rowStyle.push_back (0); }
    }
    if (! stackRows.empty())
    {
        d.h1 ("Tracks stacking up");
        d.para ("These pairs add up in phase in one range. That is fine for a deliberate layer, but stacked peaks make the master limiter work harder.");
        auto& t = d.table ({ "Tracks", "Range", "Added when summed", "How often", "Where", "What to do" }, { 2.2f, 1.6f, 1.1f, 1.4f, 1.6f, 3.6f });
        for (auto& r : stackRows) { t.rows.push_back (r.cells); t.rowStyle.push_back (0); }
    }
    d.small (std::string ("Each track is measured where its RefDeck Send sits (after its devices, as a mono sum of left and right). ") +
             (opt.volumesKnown ? "Track fader levels from Live are included. " : "Track faders are not included, so a track you've turned down cancels less than shown here. ") +
             "0 dB means unrelated; +3 to +6 dB means adding up in phase; negative means cancelling.");
    return d;
}

} // namespace refdeck
