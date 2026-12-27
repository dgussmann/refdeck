#pragma once
// Mix report: compares the mix's profile with one or more reference profiles across every metric RefDeck
// measures, and turns the differences into findings and prioritised recommendations.
// Produces a simple document (headings, paragraphs, bullets, tables) that the plugin shows on screen and
// exports as PDF or Word. Plain C++ so it can be tested without JUCE.

#include "Profile.h"
#include "MusicalTime.h"
#include <cctype>
#include <cstdio>
#include <string>
#include <vector>

namespace refdeck
{

struct DocBlock
{
    enum Type { Title, Heading, SubHeading, Paragraph, Bullet, Table, Small };
    Type type = Paragraph;
    std::string text;
    std::vector<std::string> header;
    std::vector<std::vector<std::string>> rows;
    std::vector<float> colWeights;       // relative column widths
    std::vector<int> rowStyle;           // 0 normal, 1 bold (your mix), 2 dim (reference rows), 3 highlight
};

struct Document
{
    std::string title;
    std::vector<DocBlock> blocks;
    void add (DocBlock::Type type, const std::string& t) { DocBlock b; b.type = type; b.text = t; blocks.push_back (std::move (b)); }
    void title1 (const std::string& t) { add (DocBlock::Title, t); }
    void h1 (const std::string& t) { add (DocBlock::Heading, t); }
    void h2 (const std::string& t) { add (DocBlock::SubHeading, t); }
    void para (const std::string& t) { add (DocBlock::Paragraph, t); }
    void small (const std::string& t) { add (DocBlock::Small, t); }
    void bullet (const std::string& t) { add (DocBlock::Bullet, t); }
    DocBlock& table (std::vector<std::string> header, std::vector<float> weights)
    {
        DocBlock b; b.type = DocBlock::Table; b.header = std::move (header); b.colWeights = std::move (weights);
        blocks.push_back (std::move (b));
        return blocks.back();
    }
};

struct NamedProfile { std::string name; AudioProfile profile; double lengthSec = 0; };

// A finding measured elsewhere (the Phasing page) that should join the summary and recommendations.
struct ReportFinding
{
    int priority = 2;                 // 0 high .. 2 low
    std::string area, finding, action;
    std::string whereIssue, whereBars, whereTimes;   // for the "Where in the song" table (empty: not located)
};

struct ReportOptions
{
    float psrTarget = 8.0f;
    std::string mixName = "Your mix";
    std::string dateText;
    double bpm = 0; int timeSigNum = 4, timeSigDen = 4;   // to show problem moments as bars (0 = unknown)
    std::vector<ReportFinding> extra;                     // e.g. track-against-track phasing
    // crest factor of each drum track's hits, from RefDeck Send (Lanes page); empty = not measured
    std::vector<std::pair<std::string, float>> drumHitCrest;
    // tracks that own the hits reaching the top of the main output, with their share (Lanes page, Peaks); empty = unknown
    std::vector<std::pair<std::string, float>> peakOwners;
    // for explaining missing per-track data: RefDeck Sends connected now (-1 = unknown), and whether Lanes recording is paused
    int sendsConnected = -1;
    bool lanesPaused = false;
};

// tracks whose name says they're a kick or a snare / clap (the ones the loudness advice would clip)
inline bool isKickOrSnareName (std::string n)
{
    for (auto& c : n) c = (char) std::tolower ((unsigned char) c);
    for (const char* k : { "kick", "kik", "bd ", "snare", "snr", "clap", "rim" }) if (n.find (k) != std::string::npos) return true;
    return false;
}

namespace reportdetail
{
    inline std::string f (double v, int dec = 1, bool sign = false)
    {
        if (v <= -99.0) return "-inf";
        char b[32];
        std::snprintf (b, sizeof b, sign ? "%+.*f" : "%.*f", dec, v);
        std::string s (b);
        if (s == "-0.0" || s == "+0.0" || s == "-0") s = dec > 0 ? "0.0" : "0";
        return s;
    }
    inline std::string pct (double v) { char b[16]; std::snprintf (b, sizeof b, "%.0f%%", v * 100.0); return b; }
    inline std::string time (double s)
    {
        if (s < 0) s = 0;
        const int m = (int) (s / 60.0); const int sec = (int) (s - m * 60.0);
        char b[16]; std::snprintf (b, sizeof b, "%d:%02d", m, sec); return b;
    }
    inline std::string hz (double h)
    {
        char b[16];
        if (h >= 1000.0) std::snprintf (b, sizeof b, h >= 10000 ? "%.0f kHz" : "%.1f kHz", h / 1000.0);
        else std::snprintf (b, sizeof b, "%.0f Hz", h);
        std::string s (b);
        auto p = s.find (".0 kHz"); if (p != std::string::npos) s.erase (p, 2);
        return s;
    }

    struct Stat { double mean = 0, lo = 0, hi = 0; };
    template <typename Fn> Stat stat (const std::vector<NamedProfile>& refs, Fn get)
    {
        Stat s; bool first = true; double sum = 0; int n = 0;
        for (auto& r : refs)
        {
            const double v = get (r.profile);
            sum += v; ++n;
            if (first) { s.lo = s.hi = v; first = false; } else { s.lo = std::min (s.lo, v); s.hi = std::max (s.hi, v); }
        }
        s.mean = n ? sum / n : 0.0;
        return s;
    }
    inline std::string range (const Stat& s, int dec = 1, bool sign = false, int n = 2)
    {
        if (n < 2) return "-";
        return f (s.lo, dec, sign) + " to " + f (s.hi, dec, sign);
    }

    struct OctaveInfo { const char* name; const char* sources; };
    inline OctaveInfo octaveInfo (double centre)
    {
        if (centre < 45)    return { "deep sub", "sub bass, 808 tails and the very bottom of the kick" };
        if (centre < 90)    return { "sub", "the kick's fundamental and the sub bass" };
        if (centre < 180)   return { "bass body", "the bass's body, the kick's punch and toms" };
        if (centre < 360)   return { "low-mids (warmth / mud)", "bass harmonics, pads, guitars and vocal body" };
        if (centre < 720)   return { "lower mids (boxiness)", "pads, synths, snare body and reverb build-up" };
        if (centre < 1400)  return { "mids (honk / nasal)", "leads, vocals and the snare" };
        if (centre < 2800)  return { "upper mids (bite)", "leads, vocals, guitars and bass distortion" };
        if (centre < 5600)  return { "presence", "vocal presence, snare crack, hats and distorted bass" };
        if (centre < 11000) return { "brilliance", "hats, cymbals and sibilance" };
        return { "air", "cymbals, air and reverb shimmer" };
    }

    struct Rec { int priority; std::string area, finding, action; };   // priority 0 high .. 2 low

    // Turns the moments where something was measured into "bars 17-24, 49 and 81-88" (or times when the
    // song position / tempo isn't known). Moments closer than a bar are joined; short blips are dropped.
    struct Where { std::string bars, times; size_t ranges = 0; bool empty() const { return ranges == 0; } };
    struct Locator
    {
        bool host = false; double bpm = 0; int num = 4, den = 4;
        bool useBars() const { return host && bpm > 0; }
        double barSec() const { return 60.0 / bpm * std::max (1, num) * 4.0 / std::max (1, den); }
        int bar (double t) const { return secondsToBarsBeats (t, bpm, num, den).bar; }

        Where describe (std::vector<double> t, double hop, size_t minHits, size_t maxShown = 8) const
        {
            Where w;
            if (t.empty()) return w;
            std::sort (t.begin(), t.end());
            const double gap = std::max (2.0 * hop, useBars() ? barSec() : 2.0);
            struct R { double a, b, last; size_t hits; };
            std::vector<R> rs;
            for (double x : t)
            {
                if (! rs.empty() && x - rs.back().last <= gap) { rs.back().b = std::max (rs.back().b, x + hop); rs.back().last = x; ++rs.back().hits; }
                else rs.push_back ({ x, x + hop, x, 1 });
            }
            rs.erase (std::remove_if (rs.begin(), rs.end(), [minHits] (const R& r) { return r.hits < minHits; }), rs.end());
            w.ranges = rs.size();
            if (rs.empty()) return w;
            std::vector<std::string> barParts, timeParts;
            int lastBar = -1;
            for (auto& r : rs)
            {
                std::string tp = time (r.a);
                if (r.b - r.a >= 1.5) tp += "-" + time (r.b);
                timeParts.push_back (tp);
                if (useBars())
                {
                    // a moment stands for a window around it: one that only grazes a bar line doesn't pull in the neighbouring bar
                    const int b1 = std::max (bar (r.a + 0.5 * hop), lastBar + 1), b2 = std::max (b1, bar (r.last - 0.5 * hop));
                    if (b2 < b1) continue;
                    barParts.push_back (b1 == b2 ? std::to_string (b1) : std::to_string (b1) + "-" + std::to_string (b2));
                    lastBar = b2;
                }
            }
            auto join = [maxShown] (const std::vector<std::string>& v)
            {
                std::string out;
                const size_t n = std::min (v.size(), maxShown);
                for (size_t i = 0; i < n; ++i) out += (i == 0 ? "" : (i + 1 == n && v.size() <= maxShown) ? " and " : ", ") + v[i];
                if (v.size() > maxShown) out += " and " + std::to_string (v.size() - maxShown) + " more places";
                return out;
            };
            w.times = join (timeParts) + (host ? "" : " (time into the analysis)");
            if (useBars() && ! barParts.empty())
            {
                const bool one = barParts.size() == 1 && barParts[0].find ('-') == std::string::npos;
                w.bars = (one ? "bar " : "bars ") + join (barParts);
            }
            return w;
        }
        // the phrase used in findings: "at bars 17-24 and 49" / "at 0:32-0:45"
        static std::string at (const Where& w) { return w.empty() ? std::string() : "at " + (w.bars.empty() ? w.times : w.bars); }
    };
    inline const char* prioName (int p) { return p == 0 ? "High" : p == 1 ? "Medium" : "Low"; }
}

// Build the report. `refs` must hold at least one valid profile.
inline Document buildReport (const AudioProfile& mix, const std::vector<NamedProfile>& refs, const ReportOptions& opt)
{
    using namespace reportdetail;
    Document d;
    d.title = "RefDeck mix report";
    const int nRefs = (int) refs.size();
    const bool many = nRefs > 1;
    std::vector<Rec> recs;
    std::vector<std::string> matches;   // what already lines up
    struct LocRow { std::string issue; Where where; };
    std::vector<LocRow> located;        // location-specific findings for the "Where in the song" table
    const auto& ts = mix.series;
    Locator loc; loc.host = ts.hostTime; loc.bpm = opt.bpm; loc.num = opt.timeSigNum; loc.den = opt.timeSigDen;
    auto meanOf = [] (const std::vector<float>& v) { double a = 0; for (float x : v) a += x; return v.empty() ? 0.0 : a / (double) v.size(); };
    // frames of one octave that pass a test while the octave is active (within 10 dB of its average energy)
    auto octFrames = [&] (size_t b, auto test)
    {
        std::vector<double> t;
        if (b >= ts.octEnergy.size()) return t;
        const double meanE = meanOf (ts.octEnergy[b]);
        const size_t n = std::min (ts.frameTime.size(), ts.octEnergy[b].size());
        for (size_t k = 0; k < n; ++k)
        {
            double total = 0;   // the band must carry a real share of that moment (not just leakage from its neighbours)
            for (auto& e : ts.octEnergy) if (k < e.size()) total += e[k];
            if (ts.octEnergy[b][k] > meanE * 0.1 && ts.octEnergy[b][k] > total * 0.01 && test (k)) t.push_back (ts.frameTime[k]);
        }
        return t;
    };
    auto addWhere = [&] (Rec& r, const std::string& issue, const Where& w, const std::string& verb = "Heard")
    {
        if (w.empty()) return;
        r.finding += " " + verb + " " + Locator::at (w) + ".";
        located.push_back ({ issue, w });
    };

    auto refAvgName = [&] { return many ? std::string ("the references") : std::string ("the reference"); };
    auto refPoss = [&] { return many ? std::string ("the references'") : std::string ("the reference's"); };

    // ---------------- headline numbers ----------------
    const Stat I   = stat (refs, [] (const AudioProfile& p) { return (double) p.integrated; });
    const Stat TP  = stat (refs, [] (const AudioProfile& p) { return (double) p.truePeak; });
    const Stat PLR = stat (refs, [] (const AudioProfile& p) { return (double) p.plr; });
    const Stat PSR = stat (refs, [] (const AudioProfile& p) { return (double) p.psrMedian; });
    const Stat DPSR = stat (refs, [] (const AudioProfile& p) { return (double) p.dropPsr(); });   // PSR in the drops
    const Stat P10 = stat (refs, [] (const AudioProfile& p) { return (double) p.psrP10; });
    const Stat P90 = stat (refs, [] (const AudioProfile& p) { return (double) p.psrP90; });
    const Stat LRA = stat (refs, [] (const AudioProfile& p) { return (double) std::max (0.0f, p.lra); });
    const Stat ABV = stat (refs, [&] (const AudioProfile& p) { return (double) p.shareAtOrAbove (opt.psrTarget); });
    const Stat WL  = stat (refs, [] (const AudioProfile& p) { return (double) p.widthLow; });
    const Stat WH  = stat (refs, [] (const AudioProfile& p) { return (double) p.widthHigh; });
    const Stat CA  = stat (refs, [] (const AudioProfile& p) { return (double) p.corrAll; });
    const Stat CL  = stat (refs, [] (const AudioProfile& p) { return (double) p.corrLowAll; });

    // ---- where the peaks come from: one drum-aware piece of advice for every recommendation that says "trim the peaks" ----
    // With RefDeck Send on the drums, RefDeck knows whether they're already clipped (hit crest factor) and which tracks own the
    // hits that reach the top of the master (Lanes, Peaks). Advice to clip the kick and snare is only given when they need it.
    auto peakAdvice = [&]
    {
        std::vector<std::pair<std::string, float>> hard, soft;
        for (auto& [n, c] : opt.drumHitCrest) if (c > 0) (c <= 9.5f ? hard : soft).push_back ({ n, c });
        auto list = [&] (const std::vector<std::pair<std::string, float>>& v)
        {
            std::string s; for (size_t i = 0; i < v.size() && i < 4; ++i) s += (i ? ", " : "") + v[i].first + " " + f (v[i].second) + " dB"; return s;
        };
        std::vector<std::pair<std::string, float>> others;   // peak owners that aren't drums whose hits are already dense
        for (auto& o : opt.peakOwners)
        {
            bool isHard = false; for (auto& h : hard) if (h.first == o.first) isHard = true;
            if (! isHard && ! isKickOrSnareName (o.first)) others.push_back (o);
        }
        auto owners = [&] (const std::vector<std::pair<std::string, float>>& v)
        {
            std::string s; for (size_t i = 0; i < v.size() && i < 4; ++i) s += (i ? ", " : "") + v[i].first + " " + pct (v[i].second); return s;
        };
        const std::string stop = " Stop when the PSR in the drops reaches about " + f (DPSR.mean) + " dB.";
        if (! hard.empty() && soft.empty())
            return "Your kick and snare hits are already dense (crest factor of their hits: " + list (hard) + "; a short, punchy drum usually reads 12-18 dB). "
                   "That comes from clipping, limiting or saturation on those tracks, or from the samples themselves: long, sub-heavy kicks read low even unprocessed. "
                   "Either way more clipping there would only add distortion. The hits stick out because the body sags between them: raise what plays between the hits instead - "
                   "ease sidechain ducking on the bass and mids (a lower ratio, less depth, a release of about 60-100 ms), add sustain and saturation on the mid bass, "
                   "or a sustained layer or louder atmos in the drops (the Lanes page's Body lane shows what fills the gaps)."
                   + (others.empty() ? std::string() : " Other tracks also reach the top of your master: " + owners (others) + " (Lanes page, Peaks lane) - 1-2 dB of clipping on those is fine.")
                   + " If peaks still need trimming, use a clipper of about 1-2 dB on the master before the limiter." + stop;
        if (! soft.empty())
            return "Trim the peaks in small amounts at several places rather than all at the limiter: about 1-2 dB of clipping on " + list (soft) + " (crest factor of their hits; "
                   + (hard.empty() ? std::string() : list (hard) + " are already dense, leave those; ") + "a clipped or saturated drum reads about 6-9 dB), at most 1 dB on the drum bus, "
                   "a clipper of about 2 dB on the master before the limiter, then limiter drive until it shows 3-5 dB of gain reduction on the loudest hits." + stop;
        if (! opt.peakOwners.empty())
            return "Trim the peaks where they come from. The hits that reach the top of your master belong mostly to " + owners (opt.peakOwners) + " (Lanes page, Peaks lane); "
                   "your kick and snare tracks hardly reach it, so clipping them would change nothing. Take 1-2 dB off the peaks of those tracks (a clipper on each, "
                   "unless one is already dense), add a clipper of about 2 dB on the master before the limiter, then limiter drive until it shows 3-5 dB of gain "
                   "reduction on the loudest hits." + stop;
        return "Trim the peaks in small amounts at several places rather than all at the limiter: about 1-2 dB of clipping on the kick and snare tracks, at most 1 dB on the drum bus, "
               "a clipper of about 2 dB on the master before the limiter, then limiter drive until it shows 3-5 dB of gain reduction on the loudest hits." + stop
               + " (With RefDeck Send on the drum tracks, RefDeck checks first whether their hits are already dense.)";
    };

    // ---- loudness ----
    // A loudness gap has several possible causes, and the fix differs for each. Integrated loudness = true peak - PLR,
    // so the gap splits into "peak level" (where the master's peaks sit) and "density" (how far the body sits below
    // them). Only the density part is helped by more clipping or limiting; advising that when the mix is already as
    // dense as the references just squashes it further.
    const Stat LOUD  = stat (refs, [] (const AudioProfile& p) { return (double) p.stP95; });
    const Stat QUIET = stat (refs, [] (const AudioProfile& p) { return (double) p.stP10; });
    auto octDiff = [&] (double fLo, double fHi)   // mean loudness-matched difference over the octaves in [fLo, fHi]
    {
        double sum = 0; int n = 0;
        for (size_t b = 0; b < mix.octaves.size(); ++b)
            if (mix.octaves[b].centre >= fLo && mix.octaves[b].centre <= fHi)
            {
                const Stat o = stat (refs, [b] (const AudioProfile& p) { return b < p.octaves.size() ? (double) p.octaves[b].relDb : -120.0; });
                if (o.mean > -110.0) { sum += mix.octaves[b].relDb - o.mean; ++n; }
            }
        return n ? sum / n : 0.0;
    };
    const double dI = mix.integrated - I.mean;
    const double dPLR = mix.plr - PLR.mean;
    const double dPsrTyp = mix.dropPsr() - DPSR.mean;   // density judged in the drops, not across quiet sections
    if (dI <= -1.0)
    {
        const double gap = -dI;
        const double unused = std::max (0.0, -1.0 - (double) mix.truePeak);                 // room left under a -1 dBTP ceiling
        const double refsAbove = std::max (0.0, TP.mean - std::max (-1.0, (double) mix.truePeak)); // references peaking higher than -1 / your peak
        const double quietGap0 = mix.stP10 - QUIET.mean;
        // as dense as the references in the drops; a song-wide PLR gap that comes from quieter sections is contrast, not density
        const bool alreadyDense = dPsrTyp <= 0.5 && (dPLR <= 0.5 || quietGap0 <= -1.5);
        const double density = alreadyDense ? 0.0 : std::max (0.0, std::min (dPLR, dPsrTyp + 1.0));
        const double dropGap = mix.stP95 - LOUD.mean;                                        // loudest 5%: the drops
        const double quietGap = mix.stP10 - QUIET.mean;
        const double sub = octDiff (20, 70), presence = octDiff (1400, 5700);

        std::vector<std::string> causes, steps;
        int prio = gap >= 3.0 ? 0 : 1;
        if (unused >= 0.5)
        {
            causes.push_back ("your peaks stop at " + f (mix.truePeak) + " dBTP, leaving " + f (unused) + " dB unused below -1 dBTP");
            steps.push_back ("Raise the level into the limiter (its input, or a Utility before it) by about " + f (std::min (gap, unused)) + " dB, until the true peak reaches -1 dBTP.");
        }
        if (density >= 0.5)
        {
            causes.push_back ("your hits stick out further above the body than " + refPoss() + " (PSR in the drops " + f (mix.dropPsr()) + " vs " + f (DPSR.mean) + " dB; PLR " + f (mix.plr) + " vs " + f (PLR.mean) + " LU)");
            steps.push_back (peakAdvice());
        }
        if (refsAbove >= 0.5)
        {
            causes.push_back (std::string (many ? "the references" : "the reference") + " peak higher (" + f (TP.mean, 1, true) + " dBTP on average vs your " + f (mix.truePeak, 1, true) + ")");
            steps.push_back ("That gap is peak level, not punch. For a club or DJ version, a limiter ceiling of -0.5 to -0.3 dBTP gains about " + f (std::min (refsAbove, std::max (0.0, -0.3 - std::max (-1.0, (double) mix.truePeak)))) +
                             " dB with no extra squashing; keep a -1 dBTP version for streaming, where loudness is normalised anyway.");
        }
        if (quietGap <= -1.5 && dropGap > dI + 0.5)
        {
            causes.push_back ("your quieter sections sit lower than " + refPoss() + " (quietest 10% " + f (mix.stP10) + " vs " + f (QUIET.mean) + " LUFS) - the drops are only " + f (std::max (0.0, -dropGap)) + " dB quieter");
            steps.push_back ("That is contrast, not a fault: the integrated figure averages the whole song. Judge loudness by the drops (loudest 5% of the song in the table below).");
        }
        if (sub >= 1.5)
        {
            causes.push_back ("there is more deep sub than in " + refAvgName() + " (+" + f (sub) + " dB below 70 Hz), which uses peak headroom without sounding much louder");
            steps.push_back ("Trim 1-2 dB below about 50 Hz (or raise the sub's high-pass a little), then give the freed headroom back to the limiter.");
        }
        if (presence <= -1.5)
        {
            causes.push_back ("there is less 2-4 kHz presence than in " + refAvgName() + " (" + f (presence, 1, true) + " dB) - the range ears and loudness meters weight most");
            steps.push_back ("Add presence with saturation on the mid bass and leads, or a broad +1 dB bell around 3 kHz before the master clipper.");
        }
        if (alreadyDense)
            steps.push_back ("Don't add more clipping or limiting: in the drops your mix is already as dense as " + refAvgName() + " (PSR " + f (mix.dropPsr()) + " vs " + f (DPSR.mean) + " dB), so more would only cost punch.");
        if (causes.empty())
        {
            causes.push_back ("the gap is spread over peak level and density");
            steps.push_back ("Raise the limiter input in 0.5 dB steps while watching the PSR in the drops; stop before it drops below about " + f (DPSR.mean - 0.5) + " dB.");
        }
        // only a density shortfall is a real mix problem; peak level, contrast and a dense-enough mix make it low priority
        if (density < 0.5 && unused < 0.5) prio = 2;
        std::string finding = "Your mix is " + f (gap) + " dB quieter than " + refAvgName() + " (" + f (mix.integrated) + " vs " + f (I.mean) + " LUFS integrated). Why: ";
        for (size_t i = 0; i < causes.size(); ++i) finding += (i ? "; " : "") + causes[i];
        finding += ".";
        std::string act; for (auto& st : steps) act += (act.empty() ? "" : " ") + st;
        recs.push_back ({ prio, "Loudness", finding, act });
    }
    else if (dI >= 1.0)
    {
        std::string act = "Turn down the drive into the limiter by about " + f (dI) + " dB";
        if (mix.plr < PLR.mean - 1.0) act += " - your mix is also more squashed than " + refAvgName() + ", so backing off will bring the punch back";
        act += ". Streaming services turn loud masters down anyway, so the extra level buys nothing there.";
        recs.push_back ({ dI >= 3.0 ? 0 : 1, "Loudness", "Your mix is " + f (dI) + " dB louder than " + refAvgName() + " (" + f (mix.integrated) + " vs " + f (I.mean) + " LUFS).", act });
    }
    else
    {
        // close, but quieter: say so when there is easy level left (headroom, or the references simply peak higher)
        const double unused = std::max (0.0, -1.0 - (double) mix.truePeak);
        const double refsAbove = std::max (0.0, TP.mean - std::max (-1.0, (double) mix.truePeak));
        const double gain = std::max (unused, std::min (refsAbove, std::max (0.0, -0.3 - std::max (-1.0, (double) mix.truePeak))));
        if (dI <= -0.5 && (unused >= 0.5 || refsAbove >= 0.5) && gain >= 0.3)
        {
            std::string finding = "Your mix is " + f (-dI) + " dB quieter than " + refAvgName() + " (" + f (mix.integrated) + " vs " + f (I.mean) + " LUFS), close to matching. ";
            std::string act;
            if (unused >= 0.5)
            {
                finding += "Your peaks stop at " + f (mix.truePeak) + " dBTP, so " + f (unused) + " dB is unused below -1 dBTP.";
                act = "Raise the level into the limiter by about " + f (std::min (-dI, unused)) + " dB, until the true peak reaches -1 dBTP. No extra squashing is needed.";
            }
            else
            {
                finding += std::string (many ? "The references" : "The reference") + " peak higher (" + f (TP.mean, 1, true) + " dBTP on average vs your " + f (mix.truePeak, 1, true) + "), which accounts for the gap.";
                act = "Optional, for a club or DJ version: a limiter ceiling of -0.5 to -0.3 dBTP gains about " + f (gain) + " dB with no extra squashing. Keep a -1 dBTP version for streaming.";
            }
            recs.push_back ({ 2, "Loudness", finding, act });
        }
        else matches.push_back ("Loudness: within 1 dB of " + refAvgName() + " (" + f (mix.integrated) + " vs " + f (I.mean) + " LUFS).");
    }

    // ---- true peak ----
    if (mix.truePeak > -0.95f)   // -1.0 as displayed is fine
    {
        std::string act = "For streaming, set the master limiter to True Peak mode with the ceiling at -1.0 dB, so peaks between samples don't distort after MP3/AAC conversion.";
        if (TP.mean > -1.0) act += " " + std::string (many ? "Your references peak" : "The reference peaks") + " at " + f (TP.mean, 1, true) + " dBTP on average, so a higher ceiling (up to about -0.3 dBTP) is a normal choice for a club or DJ version - just keep a separate -1 dBTP export for streaming.";
        Rec r { mix.truePeak > 0.0f ? 0 : (TP.mean > -1.0 && mix.truePeak <= 0.0f ? 2 : 1), "Peaks", "Your mix's true peak reaches " + f (mix.truePeak, 1, true) + " dBTP, above the usual -1 dBTP safety margin.", act };
        std::vector<double> t;
        for (size_t k = 0; k < ts.peakTime.size(); ++k) if (ts.peakDb[k] > -1.0f) t.push_back (ts.peakTime[k]);
        addWhere (r, "True peak above -1 dBTP", loc.describe (t, 0.1, 1), "Peaks go over");
        recs.push_back (r);
    }
    else matches.push_back ("True peak: " + f (mix.truePeak) + " dBTP, inside the -1 dBTP safety margin.");

    // ---- density (PSR) ----
    // Judged in the drops (windows within a few LU of the loudest), for the mix and the references alike: quiet intros and
    // breakdowns raise the song-wide median by design, and the Arrangement advice asks for exactly that.
    const double dPsr = mix.dropPsr() - DPSR.mean;
    const double dPsrAll = mix.psrMedian - PSR.mean;
    const float dropFloor = mix.hasDrop() ? mix.stDropFloor : -1000.0f;
    // only the loud sections are searched, so "most noticeable" points at drops, not at a sparse intro
    auto psrWhereLoud = [&] (auto test)
    {
        std::vector<double> t;
        for (size_t k = 0; k < ts.psr.size(); ++k)
            if ((k >= ts.st.size() || ts.st[k] >= dropFloor) && test (ts.psr[k])) t.push_back (ts.psrTime[k]);
        return loc.describe (t, 0.1, 5);
    };
    auto psrWhere = [&] (auto test) { std::vector<double> t; for (size_t k = 0; k < ts.psr.size(); ++k) if (test (ts.psr[k])) t.push_back (ts.psrTime[k]); return loc.describe (t, 0.1, 5); };
    const std::string inDrops = mix.hasDrop() ? "in the drops (the loudest parts of the song)" : "across the song";
    if (dPsr >= 1.0)
    {
        recs.push_back ({ dPsr >= 2.0 ? 0 : 1, "Dynamics",
            "Your mix is less dense " + inDrops + ": its PSR there is " + f (mix.dropPsr()) + " dB against " + f (DPSR.mean) + " dB for " + refAvgName() + ", so its hits stick out " + f (dPsr) + " dB further above the body of the sound.",
            peakAdvice() + " Saturating the bass and mids raises the body without adding peaks."
            + std::string (many ? " (The target is the average of all references - matching only the densest one gives a more crushed master than most of them.)" : "") });
        const float thr = (float) (DPSR.mean + 2.0);
        addWhere (recs.back(), "Least dense in the drops: PSR above " + f (thr) + " dB", psrWhereLoud ([thr] (float v) { return v > thr; }), "Most noticeable");
    }
    else if (dPsr <= -1.0)
    {
        recs.push_back ({ dPsr <= -2.0 ? 0 : 1, "Dynamics",
            "Your mix is more squashed " + inDrops + ": PSR " + f (mix.dropPsr()) + " dB against " + f (DPSR.mean) + " dB for " + refAvgName() + ".",
            "Find the stage that works hardest and back it off by about " + f (-dPsr) + " dB in total. Watch the master limiter's gain reduction (reset its peak hold first): more than about 4-5 dB on the hits is the usual cause. "
            "If one sound (often the snare) makes it jump much more than the others, that sound is too loud or too spiky at the source - check for the same sample layered on two tracks, which can add up to 6 dB of peak. "
            "Also check each clipper takes only 1-2 dB: the gain before a clipper sets how hard it works, the fader after it sets the level. "
            "Turn off clip or soft-clip options on master compressors, and leave a bus compressor off if the drums sound better without it. "
            "If the mix gets too quiet afterwards, win the level back with a master clipper of about 2 dB before the limiter, not more limiting." });
        const float thr = (float) std::min (P10.mean, DPSR.mean - 2.0);
        addWhere (recs.back(), "Most squashed: PSR below " + f (thr) + " dB", psrWhereLoud ([thr] (float v) { return v < thr; }), "Most squashed");
    }
    else
    {
        std::string m = "Density (PSR) in the drops: " + f (mix.dropPsr()) + " dB vs " + f (DPSR.mean) + " dB.";
        if (dPsrAll >= 1.0)
            m += " Across the whole song it reads " + f (mix.psrMedian) + " vs " + f (PSR.mean) + " dB because your quieter sections are more open - that is contrast, not a density problem.";
        matches.push_back (m);
    }

    // ---- contrast within the song ----
    const double spreadMix = mix.psrP90 - mix.psrP10, spreadRef = P90.mean - P10.mean;
    if (spreadMix < spreadRef - 2.0)
        recs.push_back ({ 2, "Dynamics", "Your mix's density hardly changes through the song (PSR spread " + f (spreadMix) + " dB vs " + f (spreadRef) + " dB): accents and fills are being flattened.",
            "Let phrase starts and impacts through: a slower attack on the bus compressor, less clipping on crashes and impacts, or 1-2 dB more level on the hits that start each section." });
    else if (spreadMix > spreadRef + 3.0)
    {
        recs.push_back ({ 2, "Dynamics", "Your mix's density varies a lot more than " + refPoss() + " (PSR spread " + f (spreadMix) + " dB vs " + f (spreadRef) + " dB).",
            "Find the moments where your PSR jumps (Dynamics page, PSR view) - usually a hit that is much louder than the rest, or a section with much less going on - and even them out." });
        const float hi = (float) (P90.mean + 2.0), lo = (float) (P10.mean - 2.0);
        addWhere (recs.back(), "PSR jumps above " + f (hi) + " dB", psrWhere ([hi] (float v) { return v > hi; }), "Jumps up");
        const auto w = psrWhere ([lo] (float v) { return v < lo; });
        if (! w.empty()) { recs.back().finding += " Drops " + Locator::at (w) + "."; located.push_back ({ "PSR drops below " + f (lo) + " dB", w }); }
    }

    const double dLra = std::max (0.0f, mix.lra) - LRA.mean;
    if (dLra <= -2.0)
        recs.push_back ({ 1, "Arrangement", "Less contrast between sections: loudness range " + f (mix.lra) + " LU vs " + f (LRA.mean) + " LU.",
            "Make intros and breakdowns quieter and sparser so the drops land harder: 3-4 dB of gain automation on the master before its compressor and limiter (quieter and less squashed in one move), "
            "keep the sub and kick out until the drop, sweep a high-pass on the intro pads from about 300 Hz down to 20 Hz over the last 8 bars, and leave a beat of near-silence just before the drop. "
            "Aim for the quietest 10% of the song around " + f (QUIET.mean) + " LUFS short-term (now " + f (mix.stP10) + ")."
            + std::string (mix.seconds < 150.0 ? " Note: a short piece with one drop naturally measures a lower loudness range than full-length references, so you don't need to match it exactly." : "") });
    else if (dLra >= 3.0)
        recs.push_back ({ 1, "Arrangement", "More contrast between sections than " + refAvgName() + ": loudness range " + f (mix.lra) + " LU vs " + f (LRA.mean) + " LU.",
            "Your quietest 10% sits at " + f (mix.stP10) + " LUFS short-term against " + f (QUIET.mean) + " for " + refAvgName() + ". If the quiet sections feel too far away, bring them up 1-3 dB (for example by easing an intro gain dip), "
            "open filters on intro layers a little earlier, or add a sustained layer (pad, noise, sub drone) to them." });
    else matches.push_back ("Section contrast: loudness range " + f (mix.lra) + " LU vs " + f (LRA.mean) + " LU.");

    // ---------------- tonal balance (octaves, loudness-matched) ----------------
    struct TonalRow { double centre; double mix, mean, lo, hi, diff; bool flag; };
    std::vector<TonalRow> tonal;
    const auto& octs = mix.octaves;
    for (size_t b = 0; b < octs.size(); ++b)
    {
        TonalRow t { octs[b].centre, octs[b].relDb, 0, 0, 0, 0, false };
        const Stat s = stat (refs, [b] (const AudioProfile& p) { return b < p.octaves.size() ? (double) p.octaves[b].relDb : -120.0; });
        t.mean = s.mean; t.lo = s.lo; t.hi = s.hi; t.diff = t.mix - t.mean;
        const double tol = many ? 1.0 : 0.0;
        const bool outside = t.mix > t.hi + tol || t.mix < t.lo - tol;
        t.flag = std::abs (t.diff) >= (many ? 2.0 : 2.5) && (outside || ! many) && t.mean > -110.0;
        tonal.push_back (t);
    }
    // group neighbouring flagged octaves that lean the same way into one recommendation
    for (size_t i = 0; i < tonal.size();)
    {
        if (! tonal[i].flag) { ++i; continue; }
        size_t j = i;
        while (j + 1 < tonal.size() && tonal[j + 1].flag && (tonal[j + 1].diff > 0) == (tonal[i].diff > 0)) ++j;
        double maxAbs = 0, avg = 0;
        for (size_t k = i; k <= j; ++k) { maxAbs = std::max (maxAbs, std::abs (tonal[k].diff)); avg += tonal[k].diff; }
        avg /= (double) (j - i + 1);
        const bool more = avg > 0;
        const double lo = tonal[i].centre, hi = tonal[j].centre;
        const auto info = octaveInfo (std::sqrt (lo * hi));
        const std::string where = i == j ? "around " + hz (lo) : hz (lo) + " to " + hz (hi);
        const std::string name = i == j ? std::string (info.name) : octaveInfo (lo).name + std::string (" to ") + octaveInfo (hi).name;
        const double amount = std::min (4.0, std::max (1.0, std::round (std::abs (avg) * 0.75 * 2.0) / 2.0));
        std::string eqShape = i == 0 ? (more ? "a low shelf cut" : "a low shelf boost")
                            : j == tonal.size() - 1 ? (more ? "a high shelf cut" : "a high shelf boost")
                            : (more ? "a broad bell cut (Q about 0.7)" : "a broad bell boost (Q about 0.7)");
        std::string act = (more ? "Turn down " : "Bring up ") + std::string (info.sources) + ". On the master, " + eqShape + " of about " + f (amount) + " dB " + where + " gets you most of the way.";
        if (maxAbs > 5.0) act += " The gap is too big for master EQ alone: fix it with the track levels or the sounds themselves.";
        if (! more && tonal[i].centre >= 2000)
            act += " Saturating or distorting the bass and leads adds energy here more naturally than EQ.";
        if (more && tonal[i].centre < 45)
            act += " A low cut at 25-30 Hz removes rumble you can't hear but the limiter has to deal with.";
        recs.push_back ({ maxAbs >= 4.0 ? 0 : maxAbs >= 3.0 ? 1 : 2, "Tone",
            std::string (more ? "More " : "Less ") + name + " than " + refAvgName() + " (" + where + "): " + f (avg, 1, true) + " dB on average, up to " + f (maxAbs) + " dB, with both tracks at the same loudness.",
            act });
        i = j + 1;
    }
    {
        int ok = 0; for (auto& t : tonal) if (! t.flag) ++ok;
        if (ok == (int) tonal.size()) matches.push_back ("Tonal balance: every octave is within " + std::string (many ? "the references' range" : "2.5 dB of the reference") + ".");
        else if (ok >= 7) matches.push_back ("Tonal balance: " + std::to_string (ok) + " of " + std::to_string (tonal.size()) + " octaves already line up.");
    }

    // ---------------- stereo ----------------
    if (mix.widthLow > 0.05f && mix.widthLow > WL.mean + 0.03)
    {
        recs.push_back ({ mix.widthLow > 0.12f ? 0 : 1, "Stereo", "Your low end (below 160 Hz) is wider than " + refPoss() + ": " + pct (mix.widthLow) + " side signal vs " + pct (WL.mean) + ".",
            "Make the bass mono: Utility with Bass Mono at 120-160 Hz on the master, and narrow (Width 0%) the sub, 808 and any widened bass layers at the source. Stereo bass loses power on club systems and in mono." });
        std::vector<double> t;
        const double meanE = meanOf (ts.lowEnergy);
        const float thr = (float) std::max (0.15, WL.mean + 0.1);
        for (size_t k = 0; k < std::min (ts.lowWidth.size(), ts.frameTime.size()); ++k)
            if (ts.lowEnergy[k] > meanE * 0.1 && ts.lowWidth[k] > thr) t.push_back (ts.frameTime[k]);
        addWhere (recs.back(), "Stereo bass (over " + pct (thr) + " side below 160 Hz)", loc.describe (t, ts.frameHop, 3), "Widest");
    }
    {
        // phase per octave: bands whose quietest-moment correlation goes clearly negative where the references' doesn't
        std::vector<std::string> bad, wheres;
        bool lowBad = false;
        for (size_t b = 0; b < mix.octaves.size(); ++b)
        {
            const Stat s = stat (refs, [b] (const AudioProfile& p) { return b < p.octaves.size() ? (double) p.octaves[b].corrLow : 1.0; });
            if (mix.octaves[b].corrLow < -0.1f && mix.octaves[b].corrLow < s.mean - 0.25)
            {
                bad.push_back (hz (mix.octaves[b].centre) + " (" + f (mix.octaves[b].corrLow, 2, true) + ", " + pct (mix.octaves[b].corrNegShare) + " of the time below 0)");
                if (mix.octaves[b].centre < 180) lowBad = true;
                const auto w = loc.describe (octFrames (b, [&] (size_t k) { return ts.octCorr[b][k] < -0.1f; }), ts.frameHop, 2);
                if (! w.empty())
                {
                    wheres.push_back (hz (mix.octaves[b].centre) + " " + Locator::at (w));
                    located.push_back ({ "Out of phase around " + hz (mix.octaves[b].centre), w });
                }
            }
        }
        if (! bad.empty())
        {
            std::string list; for (size_t i = 0; i < bad.size(); ++i) list += (i ? "; " : "") + bad[i];
            std::string act = lowBad ? "Below about 160 Hz this cancels in mono and on club systems: put Bass Mono (Utility, 120-160 Hz) on the master and remove chorus, phasers, wideners or Haas delays from the bass and sub tracks. "
                                     : "";
            act += "Correlation compares the left and right channels, so two separate mono tracks can't cause this - look for one stereo source (a stereo sample, widener, chorus or Haas delay). "
                   "Find it by switching suspects to mono one at a time (Utility Width 0%) while watching the Correlation page. "
                   "Then keep that sound's body mono and its top wide: a side-only low cut at 2-3 kHz (an EQ in mid/side mode), or less width. "
                   "If the sound gets thinner or quieter in mono, its two sides cancel - use just one channel (Utility input Left or Right) and add width with a reverb send instead. "
                   "For layered copies of the same sound, also try flipping one layer's polarity. "
                   "Two separate tracks cancelling each other (kick against sub, doubled layers) don't show up here at all - check the Phasing page, which compares tracks with each other using RefDeck Send.";
            std::string whereTxt;
            if (! wheres.empty())
            {
                whereTxt = " Observed";
                for (size_t i = 0; i < wheres.size(); ++i) whereTxt += (i ? ";" : "") + std::string (" ") + wheres[i];
                whereTxt += ".";
                act += " Loop those bars and solo or mute the tracks playing there to find the culprit.";
            }
            recs.push_back ({ lowBad ? 0 : 1, "Phase", "Parts of your mix go out of phase (correlation at its lowest moments): " + list + "." + whereTxt, act });
        }
        else matches.push_back ("Stereo phase: no band of the mix goes clearly out of phase between left and right (the Phasing page checks tracks against each other).");
    }
    const double dW = mix.widthHigh - WH.mean;
    if (dW >= 0.08)
        recs.push_back ({ 2, "Stereo", "Your mix is wider above 160 Hz: " + pct (mix.widthHigh) + " side signal vs " + pct (WH.mean) + ".",
            "If it sounds diffuse or weak in mono, reduce width on the busiest layers (pads, leads, FX) rather than on the master." });
    else if (dW <= -0.06)
        recs.push_back ({ 2, "Stereo", "Your mix is narrower above 160 Hz: " + pct (mix.widthHigh) + " side signal vs " + pct (WH.mean) + ".",
            "Add width to hats, FX, pads or backing layers (panning, short stereo delays, chorus) - keep the kick, bass, snare and lead vocal centred." });
    else matches.push_back ("Stereo width: " + pct (mix.widthHigh) + " vs " + pct (WH.mean) + " side signal above 160 Hz.");

    {
        // balance: power lean per octave (dB louder on one side)
        auto leanDb = [] (float b) { b = std::clamp (b, -0.99f, 0.99f); return 10.0 * std::log10 ((1.0 + b) / (1.0 - b)); };
        std::vector<std::string> leans;
        for (size_t b = 0; b < mix.octaves.size(); ++b)
        {
            const auto& o = mix.octaves[b];
            if (std::abs (leanDb (o.balance)) >= 1.0 && o.relDb > -60.0f)
            {
                const bool right = o.balance > 0;
                std::string txt = hz (o.centre) + " leans " + (right ? "right" : "left") + " by " + f (std::abs (leanDb (o.balance))) + " dB";
                const auto w = loc.describe (octFrames (b, [&] (size_t k) { const double l = leanDb (ts.octBal[b][k]); return right ? l >= 2.0 : l <= -2.0; }), ts.frameHop, 5);
                if (! w.empty())
                {
                    txt += " (most " + Locator::at (w) + ")";
                    located.push_back ({ hz (o.centre) + " leans " + (right ? "right" : "left"), w });
                }
                leans.push_back (txt);
            }
        }
        if (! leans.empty())
        {
            std::string list; for (size_t i = 0; i < leans.size(); ++i) list += (i ? "; " : "") + leans[i];
            recs.push_back ({ std::abs (leanDb (mix.balanceAll)) >= 1.0 ? 1 : 2, "Balance", "Your mix is off-centre: " + list + ".",
                "Look at the Stereo Image page to find the element that sits to one side in that range (often a panned synth or an auto-pan), and re-centre or balance it." });
        }
        else matches.push_back ("Left/right balance: centred in every octave.");
    }
    if (mix.corrAll < CA.mean - 0.15)
        recs.push_back ({ 2, "Stereo", "Overall correlation is lower than " + refPoss() + " (" + f (mix.corrAll, 2) + " vs " + f (CA.mean, 2) + "): the mix will lose more in mono.",
            "Reduce stereo wideners and very wide reverbs; check the mix in mono." });

    // sort: priority, then the order found
    for (const auto& x : opt.extra)
    {
        recs.push_back ({ x.priority, x.area, x.finding, x.action });
        if (! x.whereIssue.empty() && ! (x.whereBars.empty() && x.whereTimes.empty()))
        {
            Where w; w.bars = x.whereBars; w.times = x.whereTimes.empty() ? x.whereBars : x.whereTimes; w.ranges = 1;
            located.push_back ({ x.whereIssue, w });
        }
    }
    std::stable_sort (recs.begin(), recs.end(), [] (const Rec& a, const Rec& b) { return a.priority < b.priority; });

    // ================= document =================
    d.title1 ("RefDeck mix report");
    {
        std::string meta = opt.dateText.empty() ? "" : opt.dateText + ". ";
        meta += "Mix analysed: " + time (mix.seconds) + " of audio. Compared with " + std::to_string (nRefs) + (nRefs == 1 ? " reference" : " references") + ". PSR target: " + f (opt.psrTarget, 0) + " dB.";
        d.small (meta);
    }

    d.h1 ("Summary");
    {
        int high = 0, med = 0; for (auto& r : recs) { if (r.priority == 0) ++high; else if (r.priority == 1) ++med; }
        std::string s;
        if (recs.empty()) s = "Your mix lines up with " + refAvgName() + " on every measure RefDeck checks. Nothing needs changing to match it.";
        else s = std::to_string (recs.size()) + (recs.size() == 1 ? " difference" : " differences") + " worth looking at (" + std::to_string (high) + " high, " + std::to_string (med) + " medium priority). "
                 "The most important ones first:";
        d.para (s);
        for (size_t i = 0; i < std::min<size_t> (recs.size(), 5); ++i) d.bullet (recs[i].finding);
        // how the mix was played: from the start? looped or jumped back (parts counted twice)?
        double tMin = 1e9, tMax = -1e9; int jumpsBack = 0;
        for (size_t k = 0; k < ts.frameTime.size(); ++k)
        {
            const double t = ts.frameTime[k];
            tMin = std::min (tMin, t); tMax = std::max (tMax, t);
            if (k > 0 && t < ts.frameTime[k - 1] - 1.0) ++jumpsBack;
        }
        const bool known = ts.hostTime && ! ts.frameTime.empty();
        const double repeated = known ? mix.seconds - (tMax - tMin) : 0.0;
        const bool fromStart = known && tMin < 5.0;
        if (known && (jumpsBack > 0 || repeated > 6.0))
            d.small ("Part of the song played more than once (the transport looped or jumped back" + std::string (repeated > 6.0 ? ", about " + time (repeated) + " counted twice" : "") +
                     "), so those bars weigh more in the results. For a clean read: turn the loop off, Reset analysis, play once from the start and stop at the end of the song.");
        if (mix.seconds < 120.0 && ! (fromStart && jumpsBack == 0))
            d.small ("Only " + time (mix.seconds) + " of the mix was analysed. Results are more reliable when the whole song (or at least 2 minutes covering the drops and the quieter parts) has played.");
        else if (mix.seconds < 120.0)
            d.small ("Analysed from the start of the song to " + time (tMax) + ". If the song is longer, play it to the end before creating the report.");
    }

    d.h1 ("Recommendations");
    if (recs.empty()) d.para ("No changes needed.");
    else
    {
        auto& t = d.table ({ "#", "Priority", "Area", "What we found", "What to do" }, { 0.35f, 0.8f, 0.9f, 3.0f, 4.2f });
        for (size_t i = 0; i < recs.size(); ++i)
        {
            t.rows.push_back ({ std::to_string (i + 1), prioName (recs[i].priority), recs[i].area, recs[i].finding, recs[i].action });
            t.rowStyle.push_back (recs[i].priority == 0 ? 3 : 0);
        }
    }
    if (! matches.empty())
    {
        d.h2 ("Already matching");
        for (auto& m : matches) d.bullet (m);
    }

    d.h1 ("Where in the song");
    if (located.empty())
        d.para (ts.empty() ? "No timing was recorded for this analysis." : "None of the findings are tied to particular places in the song.");
    else
    {
        d.para (loc.useBars() ? "Bars are counted from the start of the arrangement at " + f (opt.bpm, opt.bpm == std::floor (opt.bpm) ? 0 : 2) + " BPM in "
                                + std::to_string (opt.timeSigNum) + "/" + std::to_string (opt.timeSigDen) + " (assuming the tempo doesn't change). Loop these bars in your DAW and solo tracks to find the cause."
                              : loc.host ? "Times are song positions. Bars aren't shown because the tempo wasn't known." 
                                         : "Times are counted from when the analysis started, because the host didn't report the song position.");
        if (loc.useBars())
        {
            auto& t = d.table ({ "Issue", "Bars", "Song position" }, { 2.4f, 2.6f, 2.6f });
            for (auto& l : located) { t.rows.push_back ({ l.issue, l.where.bars.empty() ? "-" : l.where.bars, l.where.times }); t.rowStyle.push_back (0); }
        }
        else
        {
            auto& t = d.table ({ "Issue", loc.host ? "Song position" : "Time into the analysis" }, { 2.4f, 5.2f });
            for (auto& l : located) { t.rows.push_back ({ l.issue, l.where.times }); t.rowStyle.push_back (0); }
        }
    }

    d.h1 ("Tracks compared");
    {
        auto& t = d.table ({ "Track", "Length", "Integrated (LUFS)", "True peak (dBTP)", "PLR (LU)", "PSR typical (dB)", "Loudness range (LU)", "Width >160 Hz", "Correlation" },
                           { 2.6f, 0.8f, 1, 1, 0.8f, 1, 1, 0.9f, 0.9f });
        auto row = [&] (const std::string& name, double len, const AudioProfile& p, int style)
        {
            t.rows.push_back ({ name, time (len), f (p.integrated), f (p.truePeak, 1, true), f (p.plr), f (p.psrMedian), f (std::max (0.0f, p.lra)), pct (p.widthHigh), f (p.corrAll, 2) });
            t.rowStyle.push_back (style);
        };
        row (opt.mixName + " (analysed part)", mix.seconds, mix, 1);
        for (auto& r : refs) row (r.name, r.lengthSec, r.profile, 0);
        if (many)
        {
            t.rows.push_back ({ "Reference average", "", f (I.mean), f (TP.mean, 1, true), f (PLR.mean), f (PSR.mean), f (LRA.mean), pct (WH.mean), f (CA.mean, 2) });
            t.rowStyle.push_back (2);
        }
    }

    d.h1 ("Loudness and peaks");
    d.para ("Integrated loudness is the level of the whole track as streaming services measure it. True peak is the highest level including the peaks between samples; "
            "-1 dBTP leaves room for MP3/AAC conversion. PLR (peak to loudness ratio) is the gap between the two - lower means a louder, more limited master.");
    {
        auto& t = d.table ({ "Measure", opt.mixName, many ? "References (average)" : "Reference", "References (range)", "Difference" }, { 2.4f, 1, 1.2f, 1.3f, 1 });
        auto row = [&] (const std::string& name, double m, const Stat& s, int dec = 1, bool sign = false)
        { t.rows.push_back ({ name, f (m, dec, sign), f (s.mean, dec, sign), range (s, dec, sign, nRefs), f (m - s.mean, dec, true) }); t.rowStyle.push_back (0); };
        row ("Integrated loudness (LUFS)", mix.integrated, I);
        row ("True peak (dBTP)", mix.truePeak, TP, 1, true);
        row ("PLR, peak to loudness (LU)", mix.plr, PLR);
        const Stat STP = stat (refs, [] (const AudioProfile& p) { return (double) p.stP95; });
        const Stat STL = stat (refs, [] (const AudioProfile& p) { return (double) p.stP10; });
        row ("Loudest 5% of the song (short-term LUFS)", mix.stP95, STP);
        row ("Quietest 10% (short-term LUFS)", mix.stP10, STL);
        row ("Loudness range, LRA (LU)", std::max (0.0f, mix.lra), LRA);
    }

    d.h1 ("Dynamics");
    d.para ("PSR (peak to short-term loudness) measures how far the hits stick out above the body of the sound over 3-second windows. "
            "Around 12-14 dB suits a mix-down, 7-8 dB a loud master that keeps its punch, 5-6 dB a dense club master. "
            "Density is judged in the drops (windows within 4 LU of the loudest part of the song), because quiet intros and breakdowns raise the song-wide value by design. "
            "The typical value is the median over the whole song; the 10% and 90% values show how much it changes between sections.");
    {
        auto& t = d.table ({ "Measure", opt.mixName, many ? "References (average)" : "Reference", "References (range)", "Difference" }, { 2.4f, 1, 1.2f, 1.3f, 1 });
        auto row = [&] (const std::string& name, double m, const Stat& s)
        { t.rows.push_back ({ name, f (m), f (s.mean), range (s, 1, false, nRefs), f (m - s.mean, 1, true) }); t.rowStyle.push_back (0); };
        row ("PSR in the drops (dB)", mix.dropPsr(), DPSR);
        row ("PSR typical, whole song (dB)", mix.psrMedian, PSR);
        row ("PSR in the densest 10% (dB)", mix.psrP10, P10);
        row ("PSR in the most open 10% (dB)", mix.psrP90, P90);
        t.rows.push_back ({ "Time at or above the target (" + f (opt.psrTarget, 0) + " dB)", pct (mix.shareAtOrAbove (opt.psrTarget)), pct (ABV.mean),
                            nRefs > 1 ? pct (ABV.lo) + " to " + pct (ABV.hi) : "-", f ((mix.shareAtOrAbove (opt.psrTarget) - ABV.mean) * 100.0, 0, true) + " pts" });
        t.rowStyle.push_back (0);
    }

    d.h1 ("Tonal balance");
    d.para ("Level of each octave relative to the track's integrated loudness - the same as comparing the spectra with both tracks matched to the same loudness. "
            "A positive difference means your mix has more in that range. "
            + std::string (many ? "Differences inside the references' own range are not flagged." : "Differences under 2.5 dB are not flagged."));
    {
        auto& t = d.table ({ "Octave", "Range", opt.mixName + " (dB)", many ? "References (avg)" : "Reference", "References (range)", "Difference", "Verdict" }, { 0.9f, 1.6f, 1, 1.1f, 1.3f, 0.9f, 1.4f });
        for (auto& r : tonal)
        {
            std::string verdict = ! r.flag ? "matches" : r.diff > 0 ? (std::abs (r.diff) >= 4 ? "much too much" : "too much") : (std::abs (r.diff) >= 4 ? "much too little" : "too little");
            t.rows.push_back ({ hz (r.centre), octaveInfo (r.centre).name, f (r.mix), f (r.mean), nRefs > 1 ? f (r.lo) + " to " + f (r.hi) : "-", f (r.diff, 1, true), verdict });
            t.rowStyle.push_back (r.flag ? 3 : 0);
        }
    }

    d.h1 ("Stereo width, phase and balance");
    d.para ("Width is the share of each octave's energy that is side signal (left minus right): 0% is mono. "
            "Correlation is +1 for mono-compatible material, around 0 for very wide material, and below 0 when left and right cancel each other (it disappears in mono). "
            "'Lowest' is the correlation at the octave's worst 5% of moments.");
    {
        auto& t = d.table ({ "Octave", opt.mixName + " width", "Ref width", opt.mixName + " correlation (avg / lowest)", "Ref correlation (avg / lowest)", "Balance" }, { 0.9f, 1, 1, 1.6f, 1.6f, 1.3f });
        for (size_t b = 0; b < mix.octaves.size(); ++b)
        {
            const auto& o = mix.octaves[b];
            const Stat w = stat (refs, [b] (const AudioProfile& p) { return b < p.octaves.size() ? (double) p.octaves[b].width : 0.0; });
            const Stat c = stat (refs, [b] (const AudioProfile& p) { return b < p.octaves.size() ? (double) p.octaves[b].corr : 1.0; });
            const Stat cl = stat (refs, [b] (const AudioProfile& p) { return b < p.octaves.size() ? (double) p.octaves[b].corrLow : 1.0; });
            const double bl = std::clamp ((double) o.balance, -0.99, 0.99);
            const double lean = 10.0 * std::log10 ((1.0 + bl) / (1.0 - bl));
            const std::string bal = std::abs (lean) < 0.3 ? "centre" : f (std::abs (lean)) + " dB " + (lean > 0 ? "right" : "left");
            t.rows.push_back ({ hz (o.centre), pct (o.width), pct (w.mean), f (o.corr, 2) + " / " + f (o.corrLow, 2), f (c.mean, 2) + " / " + f (cl.mean, 2), bal });
            t.rowStyle.push_back (o.corrLow < -0.1f && o.corrLow < cl.mean - 0.25 ? 3 : 0);
        }
        t.rows.push_back ({ "All", pct (mix.widthAll), pct (stat (refs, [] (const AudioProfile& p) { return (double) p.widthAll; }).mean),
                            f (mix.corrAll, 2) + " / " + f (mix.corrLowAll, 2), f (CA.mean, 2) + " / " + f (CL.mean, 2), "" });
        t.rowStyle.push_back (1);
    }

    d.h1 ("Detail: tonal balance in third-octaves");
    {
        auto& t = d.table ({ "Band", opt.mixName + " (dB)", many ? "References (avg)" : "Reference", "Difference" }, { 1, 1, 1, 1 });
        for (size_t b = 0; b < mix.thirds.size(); ++b)
        {
            const Stat s = stat (refs, [b] (const AudioProfile& p) { return b < p.thirds.size() ? (double) p.thirds[b].relDb : -120.0; });
            const double diff = mix.thirds[b].relDb - s.mean;
            t.rows.push_back ({ hz (mix.thirds[b].centre), f (mix.thirds[b].relDb), f (s.mean), f (diff, 1, true) });
            t.rowStyle.push_back (std::abs (diff) >= 4.0 ? 3 : 0);
        }
    }

    d.h1 ("About these measurements");
    d.small ("Loudness and true peak follow ITU-R BS.1770-4 / EBU R128 (4x oversampled true peak, gated integrated loudness, EBU Tech 3342 loudness range). "
             "PSR is sampled every 100 ms from 3-second windows and gated like the loudness range, so silence and fade-outs don't count. "
             "Spectrum, width, correlation and balance come from 8192-point FFTs with 50% overlap over everything analysed. "
             "The mix is measured from what played through RefDeck before any match gain; references are measured from the whole file. "
             "Recommendations are starting points: trust your ears, and re-check in RefDeck after each change. "
             "For each check, press Reset analysis after changing the mix (otherwise the report averages before and after), turn the loop off, play from the start and stop at the end of the song. "
             "Integrated loudness averages the whole song, so a quiet intro lowers it even when the drops are as loud as the references - compare the loudest 5% for the drops. "
             "PSR and PLR show density: if they already match the references, a remaining loudness gap comes from peak level (the limiter ceiling), not from a lack of squashing.");
    return d;
}

} // namespace refdeck
