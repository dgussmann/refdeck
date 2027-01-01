#pragma once
// Mix guide report: a second report style. Instead of RefDeck's own rules, it walks the mix through the workflow of
// the Mixing & Mastering Cheat Sheet Binder (Mastering.com) - build the foundation, solve problems, check width and
// the song's arc, then the limiter stress test and the final checks - and measures each step that RefDeck can measure.
// The advice is paraphrased from the method; targets (-5 dBFS foundation peaks, 0 to +3 VU low end for EDM, 2-4 dB
// of limiting on the loudest moments, about -7 short-term LUFS in the loudest part, ceiling at -0.3 dBTP or lower...)
// come from it. Plain C++ so it can be tested without JUCE.

#include "Report.h"
#include "Lanes.h"
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace refdeck
{

inline bool isBassName (std::string n)
{
    for (auto& c : n) c = (char) std::tolower ((unsigned char) c);
    if (isKickOrSnareName (n)) return false;
    for (const char* k : { "bass", "sub", "808", "reese" }) if (n.find (k) != std::string::npos) return true;
    return false;
}

inline Document buildGuideReport (const AudioProfile& mix, const std::vector<NamedProfile>& refs, const ReportOptions& opt, const LaneStore* lanes)
{
    using namespace reportdetail;
    Document d;
    d.title = "Mix guide report";
    d.title1 ("Mix guide report");
    {
        std::string s = (opt.dateText.empty() ? std::string() : opt.dateText + ". ") + "Mix analysed: " + time (mix.seconds) + " of audio. Compared with "
                        + std::to_string (refs.size()) + (refs.size() == 1 ? " reference." : " references.");
        d.small (s);
    }
    d.para ("This report follows the order of the Mixing & Mastering Cheat Sheet Binder (Mastering.com): build the foundation, solve the "
            "consistent problems, check width and the song's arc, then run the limiter stress test and the final checks. RefDeck measures "
            "every step it can; the rest is listed as a checklist at the end. The method's own rule applies throughout: listen first, then "
            "use the numbers to confirm, and match your references rather than chasing a number.");

    if (refs.empty() || ! mix.valid()) { d.para ("Nothing to compare yet: analyse the references and play your mix."); return d; }

    const Stat INT  = stat (refs, [] (const AudioProfile& p) { return (double) p.integrated; });
    const Stat LOUD = stat (refs, [] (const AudioProfile& p) { return (double) p.stP95; });
    const Stat QUIET= stat (refs, [] (const AudioProfile& p) { return (double) p.stP10; });
    const Stat LRA  = stat (refs, [] (const AudioProfile& p) { return (double) p.lra; });
    const Stat DPSR = stat (refs, [] (const AudioProfile& p) { return (double) p.dropPsr(); });
    const Stat WLOW = stat (refs, [] (const AudioProfile& p) { return (double) p.widthLow; });
    const Stat WHI  = stat (refs, [] (const AudioProfile& p) { return (double) p.widthHigh; });
    const int nRefs = (int) refs.size();

    struct Item { int stage; std::string check, status, measured, todo; };   // status: Fix / Check / OK / Not measured
    std::vector<Item> items;
    auto add = [&] (int stage, std::string check, std::string status, std::string measured, std::string todo)
    { items.push_back ({ stage, std::move (check), std::move (status), std::move (measured), std::move (todo) }); };
    const char* stageName[] = { "1 Foundation", "2 Problems", "3 Width and focus", "4 Arc", "5 Limiter stress test", "6 Final checks" };

    Locator loc; loc.host = mix.series.hostTime; loc.bpm = opt.bpm; loc.num = opt.timeSigNum; loc.den = opt.timeSigDen;
    auto barsOf = [&] (double t0, double t1)
    {
        if (! loc.useBars()) return time (t0) + "-" + time (t1);
        return "bars " + std::to_string (loc.bar (t0)) + "-" + std::to_string (loc.bar (std::max (t0, t1 - 0.01)));
    };

    // ---------- the loudest stretch, from the Lanes page (what the method calls "the loudest part of the song") ----------
    std::string mainName;
    std::vector<LaneStore::Info> tracks;
    int nGroups = 0, nPre = 0;
    double loudAt = -1, loudLen = 30.0;
    if (lanes != nullptr)
    {
        for (auto& i : lanes->list())
        {
            if (i.isRef || i.capturedSec <= 1.0) continue;
            if (i.isMain) mainName = i.name;
            else if (i.name.find (" [pre]") != std::string::npos) ++nPre;
            else if (i.isGroup) ++nGroups;
            else if (! i.muted && ! i.stale) tracks.push_back (i);   // a muted track never reaches the main output
        }
        loudLen = std::min (30.0, std::max (2.0, lanes->extentSec() - 1.0));   // a short capture: its whole length
        std::vector<std::string> names; for (auto& i : tracks) names.push_back (i.name);
        // the loudest stretch that the track lanes cover: the main lane can hold frames from plays before the sends existed
        if (! mainName.empty() && ! names.empty())
        {
            loudAt = lanes->loudestStretchCovered (mainName, loudLen, names);
            for (double len : { 20.0, 10.0, 5.0 })                     // the sends only caught part of a loud stretch
                if (loudAt < 0 && len < loudLen) { loudLen = len; loudAt = lanes->loudestStretchCovered (mainName, loudLen, names); }
        }
    }
    const bool perTrack = lanes != nullptr && loudAt >= 0 && ! tracks.empty();
    // why there's no per-track data: say which link is missing
    std::string whyNot;
    if (! perTrack)
    {
        const std::string counts = " (Lanes holds: main output " + std::string (mainName.empty() ? "no" : "yes") + ", " + std::to_string (tracks.size()) + " tracks, "
                                   + std::to_string (nGroups) + " groups" + (nPre ? ", " + std::to_string (nPre) + " pre sends" : std::string()) + ".)";
        if (lanes == nullptr) whyNot = "No Lanes data available.";
        else if (opt.lanesPaused) whyNot = "Lanes recording is paused: turn Record on on the Lanes page, then play the song." + counts;
        else if (mainName.empty()) whyNot = "The main output hasn't been captured on the Lanes page: play the song with RefDeck on the master." + counts;
        else if (tracks.empty() && opt.sendsConnected > 0)
            whyNot = std::to_string (opt.sendsConnected) + " RefDeck Sends are connected, but no track lanes have been recorded from them yet - play the song "
                     "(Lanes record from the sends while the song plays)." + counts;
        else if (tracks.empty()) whyNot = "No RefDeck Sends have been recorded. Put RefDeck Send on the tracks (Phasing page > Add sends to tracks) and play the song." + counts;
        else whyNot = "The track lanes and the main output were never captured at the same time - play the song again with RefDeck on the master and the sends on." + counts;
    }
    struct T { std::string name; LaneStats st; double rmsAes; bool drum, bass; };
    std::vector<T> tl;
    if (perTrack)
        for (auto& i : tracks)
        {
            auto st = lanes->stats (i.name, loudAt, loudAt + loudLen, opt.psrTarget);
            if (! st.valid || st.peakDb <= -90) continue;
            const double rmsAes = st.peakDb - st.crest + 3.01;   // RMS in dBFS with a sine reading the same as its peak (AES17)
            tl.push_back ({ i.name, st, rmsAes, isKickOrSnareName (i.name), isBassName (i.name) });
        }
    const std::string where = perTrack ? " (loudest " + f (loudLen, 0) + " s, " + barsOf (loudAt, loudAt + loudLen) + ")" : "";
    const std::string needSends = whyNot.empty() ? "Play the song with RefDeck on the master and the sends on." : whyNot;

    // ================= 1 Foundation =================
    if (! tl.empty())
    {
        float drumPeak = -100; std::string drumNames;
        for (auto& t : tl) if (t.drum) { if (t.st.peakDb > drumPeak) drumPeak = t.st.peakDb; }
        for (auto& t : tl) if (t.drum && t.st.peakDb > drumPeak - 1.5f) drumNames += (drumNames.empty() ? "" : ", ") + t.name + " " + f (t.st.peakDb);
        if (drumPeak > -90)
        {
            // gain staging: the kick and snare carry the biggest peaks; nothing else should peak above them
            std::vector<std::string> out;
            for (auto& t : tl) if (! t.drum && t.st.peakDb > drumPeak + 0.5f) out.push_back (t.name + " " + f (t.st.peakDb) + " dBFS");
            if (! out.empty())
            {
                std::string l; for (size_t k = 0; k < out.size() && k < 5; ++k) l += (k ? ", " : "") + out[k];
                add (0, "Peak order (gain staging)", "Fix", "Peaking above your kick and snare (" + f (drumPeak) + " dBFS)" + where + ": " + l + ".",
                     "The kick and snare should carry the biggest peaks in the mix. Turn those tracks down on their own (clip gain or a gain plug-in before the "
                     "chain) until they peak below the drums; this is a headroom step, not the volume mix.");
            }
            else
                add (0, "Peak order (gain staging)", "OK", "Kick and snare carry the biggest peaks" + where + ": " + drumNames + " dBFS.", "Nothing to do.");

            const bool nearTarget = drumPeak >= -7.0f && drumPeak <= -3.0f;
            add (0, "Foundation peak level", nearTarget ? "OK" : "Check",
                 "Loudest kick / snare peak before the group and master buses: " + f (drumPeak) + " dBFS (method: about -5 dBFS in the loudest section).",
                 nearTarget ? "Nothing to do."
                            : "This sets headroom, not balance: select every track and move the gain together until the kick and snare peak near -5 dBFS, "
                              "so every plug-in after them has room to work.");
        }
        else
            add (0, "Peak order (gain staging)", "Not measured", "No kick or snare track found by name among the tracks with RefDeck Send.",
                 "Name the kick and snare tracks so RefDeck can find them, or check by eye: the biggest transients should peak around -5 dBFS and nothing else above them.");

        // low end: kick and bass together on a VU meter calibrated to -18 dBFS; EDM and hip-hop sit at about 0 to +3 VU
        double e = 0; std::string lowNames; int nLow = 0;
        for (auto& t : tl) if (t.bass || (t.drum && t.st.bandShare[0] + t.st.bandShare[1] > 0.5f))
        {
            e += std::pow (10.0, t.rmsAes / 10.0); ++nLow; lowNames += (lowNames.empty() ? "" : ", ") + t.name;
        }
        if (nLow > 0)
        {
            const double vu = 10.0 * std::log10 (e) + 18.0;
            const bool ok = vu >= -0.5 && vu <= 3.5;
            add (0, "Foundation low end (VU)", ok ? "OK" : "Check",
                 "Kick and bass together read about " + f (vu, 1, true) + " VU (estimated from RMS, 0 VU = -18 dBFS)" + where + ". Counted: " + lowNames + ". Method target for EDM: 0 to +3 VU.",
                 ok ? "Nothing to do."
                    : vu < -0.5 ? "The low end is light for the genre: add low end to the kick first (EQ or level), then bring the bass up until both together reach the target."
                                : "The low end is heavy: before turning anything down, cut the bass's muddy low-mids (about 150-300 Hz) - they add to the VU reading without adding weight. "
                                  "Then rebalance the kick and bass with volume.");
            // foundation depth: the gap between the transient peaks (front) and the low end (back)
            if (drumPeak > -90)
            {
                const double depth = drumPeak - (vu - 18.0);
                const bool deep = depth >= 9.0;
                add (0, "Foundation depth", deep ? "OK" : "Check",
                     "Gap between the kick / snare peaks and the low end's level: about " + f (depth) + " dB (with -5 dBFS peaks and 0 to +3 VU it is about 10-13 dB).",
                     deep ? "Nothing to do."
                          : "The transients sit close to the body, so the front and back of the mix collapse under the limiter. Shape attack and sustain separately "
                            "(a transient shaper, or a compressor with a slower attack) to bring the hits forward, rather than more clipping.");
            }
        }
        else
            add (0, "Foundation low end (VU)", "Not measured", "No bass or sub track found by name.", "Check by meter: kick and bass together around 0 to +3 VU for EDM.");
    }
    else
        add (0, "Foundation (peaks and low end)", "Not measured", "No per-track data for the loudest part of the song.", needSends);

    // ================= 2 Problems: tonal balance against the references =================
    const size_t nOct = mix.octaves.size();
    std::vector<double> diff (nOct, 0.0), lo (nOct, 0.0), hi (nOct, 0.0);
    for (size_t b = 0; b < nOct; ++b)
    {
        const Stat s = stat (refs, [b] (const AudioProfile& p) { return b < p.octaves.size() ? (double) p.octaves[b].relDb : 0.0; });
        diff[b] = mix.octaves[b].relDb - s.mean; lo[b] = s.lo; hi[b] = s.hi;
    }
    auto worstThird = [&] (double fLo, double fHi, bool excess)
    {
        double best = 0, at = 0;
        for (auto& t : mix.thirds)
            if (t.centre >= fLo && t.centre <= fHi)
            {
                const Stat s = stat (refs, [&] (const AudioProfile& p)
                {
                    for (auto& r : p.thirds) if (std::abs (r.centre - t.centre) < 1.0) return (double) r.relDb;
                    return (double) t.relDb;
                });
                const double dd = t.relDb - s.mean;
                if ((excess && dd > best) || (! excess && dd < best)) { best = dd; at = t.centre; }
            }
        return std::make_pair (at, best);
    };
    // which tracks carry most of a broad band in the loudest stretch (Lanes bands: <70 Hz, 70-250 Hz, 250 Hz-4 kHz, >4 kHz)
    auto carriers = [&] (int band)
    {
        if (! perTrack) return std::string();
        std::vector<std::pair<std::string, double>> v;
        double tot = 0;
        for (auto& t : tl) { const double w = std::pow (10.0, t.rmsAes / 10.0) * t.st.bandShare[band]; v.push_back ({ t.name, w }); tot += w; }
        if (tot <= 0) return std::string();
        std::sort (v.begin(), v.end(), [] (auto& a, auto& b) { return a.second > b.second; });
        std::string s;
        for (size_t k = 0; k < v.size() && k < 3; ++k) if (v[k].second / tot >= 0.1) s += (s.empty() ? "" : ", ") + v[k].first + " " + pct (v[k].second / tot);
        return s.empty() ? s : " Most of it comes from " + s + where + ".";
    };
    struct Prob { const char* name; double fLo, fHi; bool excess; int band; std::string fix; };
    const std::vector<Prob> probs {
        { "Excess sub", 25, 90, true, 0, "The limiter spends its headroom on sub energy and the track won't get loud. High-pass or low-shelf below the kick's and bass's fundamental, "
                                          "and compare your low-end curve with the reference on the analyser." },
        { "Light low end", 25, 90, false, 0, "The track feels light next to the reference. Add low end at the source (the kick first, then the bass); on a master, a gentle low shelf of "
                                              "1-2 dB is plenty." },
        { "Muddy low-mids", 150, 400, true, 1, "Thick and cloudy, with no separation. High-pass the supporting tracks that don't need low end, and cut the low-mid build-up on the "
                                               "offenders with a broad static cut (a dynamic EQ if it only builds up in some sections) rather than boosting the foundation." },
        { "Boxy / honky mids", 400, 1100, true, 2, "Nasal and small even when loud. Sweep a medium bell to find the resonance, then cut it." },
        { "Harsh upper mids", 1800, 5600, true, 3, "Fatiguing at loudness and worse the harder you push. Use a dynamic EQ or a resonance-hunting EQ on the band; a multiband "
                                                    "compressor if it's broad. On the mix, turn down or darken the elements that aren't the focal point - presence draws the ear." },
        { "Dull top end", 7000, 18000, false, 3, "The reference sounds more open and detailed. A gentle high shelf; if a boost only brings up hiss, use saturation or an exciter "
                                                   "for new harmonics instead." },
    };
    for (auto& p : probs)
    {
        double worst = 0; size_t wb = 0; bool outside = false;
        for (size_t b = 0; b < nOct; ++b)
        {
            const double c = mix.octaves[b].centre;
            if (c < p.fLo * 0.7 || c > p.fHi * 1.3) continue;
            const double v = diff[b];
            if ((p.excess && v > worst) || (! p.excess && v < worst)) { worst = v; wb = b; }
        }
        if (worst == 0) continue;
        outside = p.excess ? mix.octaves[wb].relDb > hi[wb] : mix.octaves[wb].relDb < lo[wb];
        const double mag = std::abs (worst);
        if (mag < 2.0 && ! outside) continue;
        const auto [at, td] = worstThird (p.fLo, p.fHi, p.excess);
        std::string m = f (worst, 1, true) + " dB around " + hz (mix.octaves[wb].centre) + " against the references' average"
                        + (outside ? " (outside their range)" : " (inside their range)") + (at > 0 ? "; strongest at " + hz (at) + " (" + f (td, 1, true) + " dB)" : "") + ".";
        if (p.excess) m += carriers (p.band);
        std::string todo = p.fix;
        if (mag > 6.0) todo += " A fix this big (over 6 dB) is a production move - change the sound or the part, not the EQ.";
        else if (mag > 3.0) todo += " More than about 3 dB is a lot for a master: make this move in the mix, on the tracks.";
        add (1, p.name, mag >= 3.0 || outside ? "Fix" : "Check", m, todo);
    }
    if (std::none_of (items.begin(), items.end(), [] (const Item& i) { return i.stage == 1; }))
        add (1, "Tonal balance", "OK", "Every octave is within 2 dB of the references' average or inside their range.", "Nothing to fix; any EQ now is enhancement, and broad, gentle moves are best.");

    // ================= 3 Width and focus =================
    {
        const bool lowWide = mix.widthLow > std::max (0.05, WLOW.mean + 0.03);
        add (2, "Low end in mono", lowWide ? "Fix" : "OK",
             "Side signal below 160 Hz: " + pct (mix.widthLow) + " (references " + pct (WLOW.mean) + ").",
             lowWide ? "Keep the kick, sub and bass in the centre: a mid/side EQ high-passing the side channel at about 100-150 Hz on the bass group or the master tightens the low end."
                     : "Nothing to do.");
        const double wd = mix.widthHigh - WHI.mean;
        const bool tooWide = wd > 0.08, tooNarrow = wd < -0.08;
        add (2, "Width of the highs", tooWide || tooNarrow ? "Check" : "OK",
             "Side signal above 160 Hz: " + pct (mix.widthHigh) + " (references " + pct (WHI.mean) + ").",
             tooWide ? "Wider than the references. Width works by contrast with the centre: keep the focal elements (kick, snare, bass, lead, vocal) narrow and let only "
                       "supporting parts (pads, hats, effects) go wide. Check the mix in mono."
             : tooNarrow ? "Narrower than the references. Widen supporting parts (pads, doubles, effects), not the focal elements; on a master, only small mid/side moves."
             : "Nothing to do.");
        if (mix.corrLowAll < 0.0f)
            add (2, "Mono compatibility", "Check", "In its worst moments the mix's correlation drops to " + f (mix.corrLowAll, 2) + " (below 0: parts cancel in mono).",
                 "Find the widened or doubled part that cancels (Stereo and Phasing pages) and narrow it or fix its phase.");
        float worstBal = 0; double balAt = 0;
        for (auto& o : mix.octaves) if (o.centre > 100 && std::abs (o.balance) > std::abs (worstBal)) { worstBal = o.balance; balAt = o.centre; }
        const double balDb = worstBal == 0 ? 0 : 10.0 * std::log10 ((1.0 + std::abs (worstBal)) / std::max (1e-6, 1.0 - std::abs (worstBal)));
        if (balDb >= 1.0)
            add (2, "Left / right balance", "Check", hz (balAt) + " leans " + (worstBal < 0 ? "left" : "right") + " by " + f (balDb) + " dB.",
                 "After panning changes, check the stereo balance meter and re-centre or mirror the element that sits to one side.");
    }

    // ================= 4 Arc: ebb and flow between sections =================
    {
        std::vector<std::pair<double, LaneStats>> secs;
        if (lanes != nullptr && ! mainName.empty())
        {
            const double extent = lanes->extentSec();
            const double step = loc.useBars() ? 8.0 * loc.barSec() : 15.0;
            for (double t = 0; t < extent; t += step)
            {
                auto st = lanes->stats (mainName, t, std::min (extent, t + step), opt.psrTarget);
                if (st.valid && st.seconds > 1.0) secs.push_back ({ t, st });
            }
        }
        const double lraGap = mix.lra - LRA.mean;
        std::string m = "Loudness range " + f (mix.lra) + " LU vs " + f (LRA.mean) + " LU; quietest 10% of the song " + f (mix.stP10) + " vs " + f (QUIET.mean) + " LUFS short-term.";
        std::string standOut;
        if (secs.size() >= 3)
        {
            std::vector<float> lv; for (auto& s : secs) lv.push_back (s.second.loudness);
            auto sorted = lv; std::sort (sorted.begin(), sorted.end());
            const float top = sorted.back(), med = sorted[sorted.size() / 2];
            size_t topAt = 0; for (size_t k = 0; k < lv.size(); ++k) if (lv[k] == top) topAt = k;
            const double step = loc.useBars() ? 8.0 * loc.barSec() : 15.0;
            m += " Loudest 8-bar section: " + barsOf (secs[topAt].first, secs[topAt].first + step) + " at " + f (top) + " LUFS, " + f (top - med) + " dB above the middle section.";
            if (top - med < 1.0) standOut = " The biggest moment hardly stands out from the rest: lift the whole mix about 1 dB into it, or pull the sections before it down.";
        }
        const bool flat = lraGap <= -2.0 || mix.stP10 - QUIET.mean >= 2.0;
        add (3, "Ebb and flow between sections", flat ? "Fix" : (standOut.empty() ? "OK" : "Check"), m,
             flat ? "Energy has to move from section to section. Use macro gain automation first - section by section, before the compressors and limiter - "
                    "so quiet sections are quieter and less squashed and the drops land harder; then thin the arrangement where it needs space." + standOut
                  : standOut.empty() ? "Nothing to do." : standOut.substr (1));
    }

    // ================= 5 Limiter stress test =================
    {
        const double loudGap = mix.stP95 - LOUD.mean;           // loudest part, short-term LUFS
        const double dPsr = mix.dropPsr() - DPSR.mean;
        bool harsh = false, lowHeavy = false;
        for (size_t b = 0; b < nOct; ++b)
        {
            const double c = mix.octaves[b].centre;
            if (c >= 1800 && c <= 5600 && diff[b] >= 2.5) harsh = true;
            if (c <= 300 && diff[b] >= 2.0) lowHeavy = true;
        }
        std::string m = "Loudest part: " + f (mix.stP95) + " vs " + f (LOUD.mean) + " LUFS short-term for the references (" + f (loudGap, 1, true) + " dB); PSR in the drops "
                        + f (mix.dropPsr()) + " vs " + f (DPSR.mean) + " dB.";
        std::string status, todo;
        if (loudGap >= -1.0 && dPsr >= -1.5 && ! harsh && ! lowHeavy)
        { status = "OK"; todo = "It holds up: it reaches the references' loudness with its depth and tone intact. The master only needs enhancement, not repair."; }
        else if (loudGap >= -1.0)
        {
            status = "Fix";
            todo = "It gets there, but something gives on the way:";
            if (dPsr < -1.5) todo += " the depth collapses (PSR in the drops " + f (-dPsr) + " dB below the references) - less limiter and more clipper on the fast transients, "
                                     "a transient shaper, and fix the mix's dynamics first;";
            if (harsh) todo += " the upper mids turn harsh - see Harsh upper mids above;";
            if (lowHeavy) todo += " the low end is heavy - see the low-end items above;";
            todo.back() = '.';
        }
        else if (dPsr <= 0.5)
        {
            status = "Fix";
            todo = "It won't get there: the mix is already as dense as the references but stays " + f (-loudGap) + " dB quieter, so more limiting only makes it denser and duller. "
                   "Energy stacked in the lows and low-mids is usually absorbing the headroom - clean up the low end (see above) and keep the low end mono, then push again.";
        }
        else
        {
            status = "Check";
            todo = "There's room left: the mix is " + f (-loudGap) + " dB quieter and less dense than the references. Push the limiter until it takes about 2-4 dB on the loudest "
                   "moments (not constantly), with a clipper shaving about 2 dB of fast transients before it.";
        }
        add (4, "Limiter stress test", status, m, todo);

        // one element triggering all of the limiting
        for (auto& [n, share] : opt.peakOwners)
            if (share >= 0.5f)
            {
                add (4, "One element hits the limiter", "Fix", n + " owns " + pct (share) + " of the hits that reach the top of the main output (Lanes page, Peaks).",
                     "When one element triggers most of the gain reduction, everything else ducks around it. Put a clipper or limiter on that track in the mix "
                     "(about 2 dB of transient shaving), or a faster attack on its bus compressor.");
                break;
            }

        const bool loudOk = mix.stP95 >= -8.0f && mix.stP95 <= -5.0f;
        add (4, "Loudness of the loudest part", loudOk ? "OK" : "Check",
             "Loudest 5% of the song: " + f (mix.stP95) + " LUFS short-term (common target about -7, louder in some electronic music; references " + f (LOUD.mean) + ").",
             loudOk ? "Nothing to do - match the references by ear at equal loudness rather than chasing the number."
                    : "Judge loudness at the loudest part of the song against the references; match them by ear rather than chasing a number.");
    }

    // ================= 6 Final checks =================
    {
        const float tp = mix.truePeak;
        const std::string st = tp > -0.1f ? "Fix" : tp > -0.3f ? "Check" : "OK";
        add (5, "True peak and ceiling", st, "True peak " + f (tp, 1, true) + " dBTP (references average " + f (stat (refs, [] (const AudioProfile& p) { return (double) p.truePeak; }).mean, 1, true) + ").",
             tp > -0.1f ? "Overs: set the limiter ceiling to -0.3 dBTP or lower so the final true peak never crosses -0.1 dBTP."
             : tp > -0.3f ? "Close to the edge: a ceiling of -0.3 dBTP or lower keeps inter-sample peaks safe after conversion."
             : "Fine. Between -1.0 and -0.3 dBTP is the usual range; -1.0 leaves more room for streaming conversion.");
        (void) INT;
    }

    // ---------- summary ----------
    int nFix = 0, nCheck = 0, nOk = 0, nNot = 0;
    for (auto& i : items) { if (i.status == "Fix") ++nFix; else if (i.status == "Check") ++nCheck; else if (i.status == "OK") ++nOk; else ++nNot; }
    d.h1 ("Summary");
    d.para (std::to_string (nFix) + " to fix, " + std::to_string (nCheck) + " to check, " + std::to_string (nOk) + " fine"
            + (nNot ? ", " + std::to_string (nNot) + " not measured" : std::string()) + ". Work through them in order - the method fixes the foundation before the problems, "
            "and the problems before any enhancement or mastering move.");
    for (auto& i : items)
        if (i.status == "Fix")
        {
            const std::string st = std::string (stageName[i.stage]).substr (2);
            d.bullet ((st == i.check ? i.check : st + " - " + i.check) + ": " + i.measured);
        }

    d.h1 ("Checklist");
    auto& t = d.table ({ "Stage", "Check", "Status", "What RefDeck measured", "What the method says to do" }, { 1.1f, 1.3f, 0.7f, 3.0f, 3.6f });
    for (auto& i : items)
    {
        t.rows.push_back ({ stageName[i.stage], i.check, i.status, i.measured, i.todo });
        t.rowStyle.push_back (i.status == "Fix" ? 3 : i.status == "OK" ? 2 : 0);
    }

    d.h1 ("Not measured by RefDeck - check these yourself");
    for (const char* s : {
        "Listening: monitors and head in an equilateral triangle, with absorption at the first reflection points - or accurate headphones.",
        "Mix export: bypass the limiter and confirm 5-6 dB of headroom; export with and without the limiter (the version without it is the one to master).",
        "Export settings: WAV or AIFF at the session's bit depth and sample rate, no normalising; dither only when reducing bit depth, once, as the very last step.",
        "Start and end: about a bar of silence before the song in the mix export, every reverb and delay tail allowed to finish; in the master, a short lead-in and a fade to digital silence.",
        "Momentary problems: notes that ring out, sibilance, level that dips in and out - clip gain or automation first, then dynamic EQ, de-esser or compression.",
        "Spatial processing last: reverb and delay on aux sends at 100% wet, so they enhance a mix that already works rather than cover problems.",
        "Mastering moves stay small: about 3 dB on a master is a lot; if a fix needs more, go back to the mix.",
        "Final QC: play the exported file in a fresh session and confirm its true peak and loudness match what you measured." })
        d.bullet (s);
    d.small ("Based on the workflow and targets of the Mixing & Mastering Cheat Sheet Binder (Mastering.com), paraphrased. RefDeck's measurements: "
             "per-track numbers come from RefDeck Send on each track (before the group and master buses); the VU reading is estimated from RMS. "
             "Compared with " + std::to_string (nRefs) + (nRefs == 1 ? " reference." : " references."));
    return d;
}

} // namespace refdeck
