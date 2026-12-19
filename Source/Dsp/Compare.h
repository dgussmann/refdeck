#pragma once
// Reference comparison: compares two groups of reference tracks (one track or several in each) on every
// measure RefDeck has, and describes how they differ - loudness and where it comes from (peak level or
// density), dynamics and contrast, tonal balance, stereo width, phase and balance. Plain C++, no JUCE.

#include "Report.h"

namespace refdeck
{

struct CompareOptions
{
    std::string nameA = "Group A", nameB = "Group B";
    std::string dateText;
};

inline Document buildComparison (const std::vector<NamedProfile>& A, const std::vector<NamedProfile>& B, const CompareOptions& opt)
{
    using namespace reportdetail;
    Document d;
    d.title = "RefDeck reference comparison";
    d.title1 ("Reference comparison");
    const std::string& nA = opt.nameA;
    const std::string& nB = opt.nameB;
    auto list = [] (const std::vector<NamedProfile>& g)
    {
        std::string s;
        for (size_t i = 0; i < g.size(); ++i) s += (i ? ", " : "") + g[i].name;
        return s;
    };
    {
        std::string meta = opt.dateText.empty() ? "" : opt.dateText + ". ";
        meta += nA + ": " + std::to_string (A.size()) + (A.size() == 1 ? " track" : " tracks") + ". " + nB + ": " + std::to_string (B.size()) + (B.size() == 1 ? " track" : " tracks") + ".";
        if (A.size() > 1 || B.size() > 1) meta += " For a group of several tracks the figures are averages; the ranges show how much the tracks inside it vary.";
        d.small (meta);
    }
    if (A.empty() || B.empty())
    {
        d.para ("Put at least one analysed reference in each group.");
        return d;
    }
    const bool manyA = A.size() > 1, manyB = B.size() > 1;
    const std::string bTxt = nB, aTxt = nA;

    // ---- the measures, with how big a difference has to be before it matters ----
    struct Measure
    {
        std::string name, unit; Stat a, b; double thr; int dec; bool sign;
        double diff() const { return b.mean - a.mean; }
        // inside-group spread: a difference smaller than half the spread of either group isn't a clear difference between the groups
        double spread() const { return std::max (a.hi - a.lo, b.hi - b.lo); }
    };
    auto M = [&] (const std::string& name, const std::string& unit, double thr, auto get, int dec = 1, bool sign = false)
    { return Measure { name, unit, stat (A, get), stat (B, get), thr, dec, sign }; };

    const auto I   = M ("Integrated loudness", "LUFS", 1.0, [] (const AudioProfile& p) { return (double) p.integrated; });
    const auto TP  = M ("True peak", "dBTP", 0.5, [] (const AudioProfile& p) { return (double) p.truePeak; }, 1, true);
    const auto PLR = M ("PLR, peak to loudness", "LU", 1.0, [] (const AudioProfile& p) { return (double) p.plr; });
    const auto LO  = M ("Loudest 5% (the drops)", "LUFS", 1.0, [] (const AudioProfile& p) { return (double) p.stP95; });
    const auto QU  = M ("Quietest 10%", "LUFS", 1.5, [] (const AudioProfile& p) { return (double) p.stP10; });
    const auto LRA = M ("Loudness range, LRA", "LU", 2.0, [] (const AudioProfile& p) { return (double) std::max (0.0f, p.lra); });
    const auto PSR = M ("PSR typical", "dB", 1.0, [] (const AudioProfile& p) { return (double) p.psrMedian; });
    const auto P10 = M ("PSR in the densest 10%", "dB", 1.0, [] (const AudioProfile& p) { return (double) p.psrP10; });
    const auto P90 = M ("PSR in the most open 10%", "dB", 1.5, [] (const AudioProfile& p) { return (double) p.psrP90; });
    const auto SPR = M ("PSR spread (open - dense)", "dB", 2.0, [] (const AudioProfile& p) { return (double) (p.psrP90 - p.psrP10); });
    const auto WL  = M ("Width below 160 Hz", "%", 0.03, [] (const AudioProfile& p) { return (double) p.widthLow; });
    const auto WH  = M ("Width above 160 Hz", "%", 0.05, [] (const AudioProfile& p) { return (double) p.widthHigh; });
    const auto CA  = M ("Correlation (whole track)", "", 0.08, [] (const AudioProfile& p) { return (double) p.corrAll; }, 2);
    const auto CL  = M ("Correlation, lowest moments", "", 0.15, [] (const AudioProfile& p) { return (double) p.corrLowAll; }, 2);

    struct Finding { double score; std::string area, text, meaning; };
    std::vector<Finding> found;
    std::vector<std::string> same;
    auto weak = [] (const Measure& m) { return std::abs (m.diff()) < 0.5 * m.spread(); };
    auto score = [&] (const Measure& m) { return std::abs (m.diff()) / m.thr * (weak (m) ? 0.4 : 1.0); };
    auto vs = [&] (const Measure& m, bool pctUnit = false)
    {
        auto v = [&] (double x) { return pctUnit ? pct (x) : f (x, m.dec, m.sign); };
        return "(" + v (m.b.mean) + " vs " + v (m.a.mean) + (m.unit.empty() || pctUnit ? "" : " " + m.unit) + ")";
    };
    auto weakNote = [&] (const Measure& m) { return weak (m) ? " The tracks inside the groups vary more than this, so it isn't a clear difference between the groups." : std::string(); };

    // ---- loudness, split into peak level and density (integrated = true peak - PLR) ----
    {
        const double dI = I.diff(), dTP = TP.diff(), dPLR = PLR.diff();
        if (std::abs (dI) >= I.thr)
        {
            // always described as B compared with A; dI = dTP - dPLR splits it into peak level and density
            const bool louder = dI > 0;
            std::string t = bTxt + " is " + f (std::abs (dI)) + " dB " + (louder ? "louder" : "quieter") + " than " + aTxt + " " + vs (I) + ".";
            const double fromPeak = louder ? dTP : -dTP, fromDensity = louder ? -dPLR : dPLR;   // both positive when they push the same way as the gap
            const std::string peakWord = louder ? "peaking higher" : "peaking lower", densWord = louder ? "a denser, more limited sound" : "a less dense, more open sound";
            std::string why;
            if (fromPeak >= 0.4 && fromDensity >= 0.4) why = " About " + f (fromPeak) + " dB of that comes from " + peakWord + " and " + f (fromDensity) + " dB from " + densWord + ".";
            else if (fromPeak >= 0.4) why = " It comes from " + peakWord + " (" + f (std::abs (dTP)) + " dB of true peak), not from density" + (fromDensity <= -0.4 ? std::string (louder ? " - it is actually less dense" : " - it is actually denser") : "") + ".";
            else if (fromDensity >= 0.4) why = " It comes from " + densWord + " (PLR " + f (std::abs (dPLR)) + " LU " + (louder ? "lower" : "higher") + "), not from the peak level.";
            found.push_back ({ score (I) * 1.5, "Loudness", t + why + weakNote (I),   // the headline difference: list it before its parts
                               "Loudness from peak level is free (a higher limiter ceiling); loudness from density costs punch. The drops and quiet sections below show where the difference sits." });
        }
        else same.push_back ("Integrated loudness: within " + f (std::max (0.1, std::abs (dI))) + " dB " + vs (I) + ".");
    }
    auto simple = [&] (const Measure& m, const std::string& area, const std::string& more, const std::string& less, const std::string& meaning, bool pctUnit = false)
    {
        const double dd = m.diff();
        if (std::abs (dd) >= m.thr)
        {
            const std::string amount = pctUnit ? f (std::abs (dd) * 100.0, 0) + " percentage points" : f (std::abs (dd), m.dec) + (m.unit.empty() ? "" : " " + (m.unit == "LUFS" || m.unit == "dBTP" ? std::string ("dB") : m.unit));
            found.push_back ({ score (m), area, bTxt + " " + (dd > 0 ? more : less) + " than " + aTxt + " by " + amount + " " + vs (m, pctUnit) + "." + weakNote (m), meaning });
        }
        else same.push_back (m.name + ": " + vs (m, pctUnit).substr (1, vs (m, pctUnit).size() - 2) + ".");
    };
    simple (TP, "Peaks", "peaks higher", "peaks lower", "A different limiter ceiling. Club and DJ masters often go to -0.3 dBTP or above; streaming masters usually stop at -1 dBTP.");
    simple (LO, "Loudness", "has louder drops", "has quieter drops", "The loudest 5% is the level of the drops, which is what a crowd hears; it is a fairer loudness comparison than the integrated figure when the arrangements differ.");
    simple (QU, "Arrangement", "has louder quiet sections", "has quieter quiet sections", "How far the intros and breakdowns sit below the drops. Quieter quiet sections make the drops land harder.");
    simple (LRA, "Arrangement", "has more contrast between sections", "has less contrast between sections", "Loudness range (LRA) measures the difference between the quieter and louder sections over the whole track.");
    simple (PSR, "Dynamics", "is less dense (hits stick out further)", "is denser (more limited, hits stick out less)",
            "PSR is how far the hits stick out above the body over 3-second windows. Lower is louder and more squashed; higher is punchier and more open.");
    simple (SPR, "Dynamics", "changes density more through the song", "keeps a steadier density through the song", "The gap between the densest and most open moments: big gaps mean breakdowns and fills open up; small gaps mean an evenly compressed track.");
    simple (WL, "Stereo", "has a wider low end", "has a narrower low end", "Side signal below 160 Hz. Club systems are mono in the low end, so wide bass loses level there and can cancel.", true);
    simple (WH, "Stereo", "is wider above 160 Hz", "is narrower above 160 Hz", "Side signal above 160 Hz: how much of the sound sits at the sides rather than in the centre.", true);
    simple (CA, "Phase", "is more mono-compatible", "is less mono-compatible", "Correlation between left and right: +1 is mono, 0 is very wide, below 0 cancels in mono.");
    simple (CL, "Phase", "holds together better in its widest moments", "goes further out of phase in its widest moments", "Correlation at the track's worst 5% of moments - what is at risk on a mono system.");

    // ---- tonal balance (octaves, loudness-matched), neighbouring octaves leaning the same way merged ----
    const size_t nOct = std::min (A.front().profile.octaves.size(), B.front().profile.octaves.size());
    struct Oct { double centre; Stat a, b; double diff; bool flag; };
    std::vector<Oct> octs;
    for (size_t k = 0; k < nOct; ++k)
    {
        auto g = [k] (const AudioProfile& p) { return k < p.octaves.size() ? (double) p.octaves[k].relDb : -120.0; };
        Oct o { A.front().profile.octaves[k].centre, stat (A, g), stat (B, g), 0, false };
        o.diff = o.b.mean - o.a.mean;
        const bool clearOfSpread = std::abs (o.diff) >= 0.5 * std::max (o.a.hi - o.a.lo, o.b.hi - o.b.lo);
        o.flag = std::abs (o.diff) >= 2.0 && o.a.mean > -100.0 && o.b.mean > -100.0 && clearOfSpread;
        octs.push_back (o);
    }
    for (size_t i = 0; i < octs.size();)
    {
        if (! octs[i].flag) { ++i; continue; }
        size_t j = i;
        while (j + 1 < octs.size() && octs[j + 1].flag && (octs[j + 1].diff > 0) == (octs[i].diff > 0)) ++j;
        double maxAbs = 0; for (size_t k = i; k <= j; ++k) maxAbs = std::max (maxAbs, std::abs (octs[k].diff));
        const bool more = octs[i].diff > 0;
        const std::string range = i == j ? hz (octs[i].centre) + " (" + octaveInfo (octs[i].centre).name + ")"
                                         : hz (octs[i].centre) + " to " + hz (octs[j].centre) + " (" + octaveInfo (octs[i].centre).name + " to " + octaveInfo (octs[j].centre).name + ")";
        found.push_back ({ maxAbs / 2.0, "Tone", bTxt + " has " + (more ? "more" : "less") + " " + range + " than " + aTxt + ": up to " + f (maxAbs) + " dB at the same loudness.",
                           std::string ("This range carries ") + octaveInfo (octs[i].centre).sources + (i != j ? std::string (" up to ") + octaveInfo (octs[j].centre).sources : std::string()) + "." });
        i = j + 1;
    }
    // overall tilt: lows (below 250 Hz) against highs (above 2.8 kHz), both loudness-matched
    {
        double lo = 0, hi = 0; int nl = 0, nh = 0;
        for (auto& o : octs) { if (o.a.mean < -100.0 || o.b.mean < -100.0) continue; if (o.centre < 250) { lo += o.diff; ++nl; } else if (o.centre > 2800) { hi += o.diff; ++nh; } }
        if (nl && nh)
        {
            const double tilt = hi / nh - lo / nl;   // positive: B brighter
            if (std::abs (tilt) >= 2.0)
                found.push_back ({ std::abs (tilt) / 2.0 + 0.1, "Tone", bTxt + " is " + (tilt > 0 ? "brighter" : "darker") + " overall than " + aTxt + ": its highs sit " + f (std::abs (tilt)) + " dB " + (tilt > 0 ? "higher" : "lower") + " relative to its lows.",
                                  tilt > 0 ? "A brighter balance sounds more forward and louder at the same level; a darker one sounds bigger and heavier on a large system." : "A darker balance sounds heavier on a large system; a brighter one more forward." });
            else same.push_back ("Overall tilt (lows against highs): within " + f (std::abs (tilt)) + " dB.");
        }
        int ok = 0; for (auto& o : octs) if (! o.flag) ++ok;
        if (ok == (int) octs.size()) same.push_back ("Tonal balance: every octave is within 2 dB at the same loudness.");
    }
    // left/right balance
    {
        auto leanDb = [] (double b) { b = std::clamp (b, -0.99, 0.99); return 10.0 * std::log10 ((1.0 + b) / (1.0 - b)); };
        const Stat ba = stat (A, [] (const AudioProfile& p) { return (double) p.balanceAll; }), bb = stat (B, [] (const AudioProfile& p) { return (double) p.balanceAll; });
        const double la = leanDb (ba.mean), lb = leanDb (bb.mean);
        if (std::abs (lb - la) >= 0.5)
            found.push_back ({ std::abs (lb - la), "Balance", bTxt + " leans " + f (std::abs (lb), 1) + " dB " + (lb >= 0 ? "right" : "left") + " and " + aTxt + " " + f (std::abs (la), 1) + " dB " + (la >= 0 ? "right" : "left") + ".",
                               "A lean of more than about 0.5 dB is usually a panned element or an off-centre effect." });
        else same.push_back ("Left/right balance: both centred within 0.5 dB.");
    }

    std::stable_sort (found.begin(), found.end(), [] (const Finding& x, const Finding& y) { return x.score > y.score; });

    // ---------------- the document ----------------
    d.h1 ("Summary");
    d.para (nA + ": " + list (A) + ".");
    d.para (nB + ": " + list (B) + ".");
    if (found.empty())
        d.para ("The two " + std::string (manyA || manyB ? "groups" : "tracks") + " are close on every measure RefDeck checks - loudness, peaks, density, contrast, tonal balance, width, phase and balance.");
    else
    {
        d.para (std::to_string (found.size()) + (found.size() == 1 ? " clear difference" : " clear differences") + ", the biggest first. Each is described as " + nB + " compared with " + nA + ".");
        for (size_t i = 0; i < std::min<size_t> (found.size(), 6); ++i) d.bullet (found[i].text);
    }

    if (! found.empty())
    {
        d.h1 ("Differences");
        auto& t = d.table ({ "#", "Area", "What differs", "What it means" }, { 0.35f, 0.9f, 3.6f, 3.4f });
        for (size_t i = 0; i < found.size(); ++i)
        {
            t.rows.push_back ({ std::to_string (i + 1), found[i].area, found[i].text, found[i].meaning });
            t.rowStyle.push_back (found[i].score >= 2.0 ? 3 : 0);
        }
    }
    if (! same.empty())
    {
        d.h2 ("Where they are alike");
        for (auto& s : same) d.bullet (s);
    }

    d.h1 ("Tracks");
    {
        auto& t = d.table ({ "Group", "Track", "Length", "Integrated (LUFS)", "True peak (dBTP)", "PLR (LU)", "PSR typical (dB)", "LRA (LU)", "Width >160 Hz", "Corr." },
                           { 0.8f, 2.4f, 0.7f, 1, 1, 0.8f, 1, 0.8f, 0.9f, 0.9f });
        auto row = [&] (const std::string& g, const NamedProfile& r)
        {
            const auto& p = r.profile;
            t.rows.push_back ({ g, r.name, time (r.lengthSec), f (p.integrated), f (p.truePeak, 1, true), f (p.plr), f (p.psrMedian), f (std::max (0.0f, p.lra)), pct (p.widthHigh), f (p.corrAll, 2) });
            t.rowStyle.push_back (0);
        };
        auto avg = [&] (const std::string& g, const std::vector<NamedProfile>& grp)
        {
            if (grp.size() < 2) return;
            auto s = [&] (auto get) { return stat (grp, get).mean; };
            t.rows.push_back ({ g, "Average", "", f (s ([] (const AudioProfile& p) { return (double) p.integrated; })), f (s ([] (const AudioProfile& p) { return (double) p.truePeak; }), 1, true),
                                f (s ([] (const AudioProfile& p) { return (double) p.plr; })), f (s ([] (const AudioProfile& p) { return (double) p.psrMedian; })),
                                f (s ([] (const AudioProfile& p) { return (double) std::max (0.0f, p.lra); })), pct (s ([] (const AudioProfile& p) { return (double) p.widthHigh; })),
                                f (s ([] (const AudioProfile& p) { return (double) p.corrAll; }), 2) });
            t.rowStyle.push_back (2);
        };
        for (auto& r : A) row (nA, r);
        avg (nA, A);
        for (auto& r : B) row (nB, r);
        avg (nB, B);
    }

    auto measureTable = [&] (const std::vector<const Measure*>& ms, bool pctUnits = false)
    {
        auto& t = d.table ({ "Measure", nA, nB, nB + " - " + nA, nA + " range", nB + " range" }, { 2.2f, 1, 1, 1, 1.2f, 1.2f });
        for (auto* m : ms)
        {
            const bool pu = pctUnits && m->unit == "%";
            auto v = [&] (double x) { return pu ? pct (x) : f (x, m->dec, m->sign); };
            const std::string diff = pu ? f (m->diff() * 100.0, 0, true) + " pts" : f (m->diff(), m->dec, true);
            t.rows.push_back ({ m->name + (m->unit.empty() || pu ? "" : " (" + m->unit + ")"), v (m->a.mean), v (m->b.mean), diff,
                                manyA ? v (m->a.lo) + " to " + v (m->a.hi) : "-", manyB ? v (m->b.lo) + " to " + v (m->b.hi) : "-" });
            t.rowStyle.push_back (std::abs (m->diff()) >= m->thr && ! weak (*m) ? 3 : 0);
        }
    };

    d.h1 ("Loudness and peaks");
    d.para ("Integrated loudness is the level of the whole track; true peak includes the peaks between samples; PLR is the gap between them (lower is louder and more limited). "
            "Integrated loudness = true peak - PLR, so a loudness difference always splits into a peak-level part and a density part. "
            "Highlighted rows differ by more than RefDeck's threshold and by more than the tracks inside each group vary.");
    measureTable ({ &I, &TP, &PLR, &LO, &QU, &LRA });

    d.h1 ("Dynamics");
    d.para ("PSR (peak to short-term loudness) measures how far the hits stick out above the body of the sound over 3-second windows. "
            "Around 12-14 dB suits a mix-down, 7-8 dB a loud master that keeps its punch, 5-6 dB a dense club master.");
    measureTable ({ &PSR, &P10, &P90, &SPR });

    d.h1 ("Tonal balance");
    d.para ("Level of each octave relative to the track's integrated loudness, so the groups are compared at the same loudness. "
            "A positive difference means " + nB + " has more in that range. Differences of 2 dB or more that are clear of the spread inside the groups are highlighted.");
    {
        auto& t = d.table ({ "Octave", "Range", nA + " (dB)", nB + " (dB)", nB + " - " + nA, "What lives there" }, { 0.8f, 1.5f, 0.9f, 0.9f, 0.9f, 3.0f });
        for (auto& o : octs)
        {
            t.rows.push_back ({ hz (o.centre), octaveInfo (o.centre).name, f (o.a.mean), f (o.b.mean), f (o.diff, 1, true), octaveInfo (o.centre).sources });
            t.rowStyle.push_back (o.flag ? 3 : 0);
        }
    }

    d.h1 ("Stereo width and phase");
    d.para ("Width is the share of energy that is side signal (0% is mono). Correlation is +1 for mono-compatible material and below 0 where left and right cancel; "
            "'lowest' is the value at the worst 5% of moments.");
    measureTable ({ &WL, &WH, &CA, &CL }, true);
    {
        auto& t = d.table ({ "Octave", nA + " width", nB + " width", nA + " correlation (avg / lowest)", nB + " correlation (avg / lowest)" }, { 0.9f, 1, 1, 1.7f, 1.7f });
        for (size_t k = 0; k < nOct; ++k)
        {
            auto w  = [k] (const AudioProfile& p) { return k < p.octaves.size() ? (double) p.octaves[k].width : 0.0; };
            auto c  = [k] (const AudioProfile& p) { return k < p.octaves.size() ? (double) p.octaves[k].corr : 1.0; };
            auto cl = [k] (const AudioProfile& p) { return k < p.octaves.size() ? (double) p.octaves[k].corrLow : 1.0; };
            t.rows.push_back ({ hz (octs[k].centre), pct (stat (A, w).mean), pct (stat (B, w).mean),
                                f (stat (A, c).mean, 2) + " / " + f (stat (A, cl).mean, 2), f (stat (B, c).mean, 2) + " / " + f (stat (B, cl).mean, 2) });
            t.rowStyle.push_back (0);
        }
    }

    d.h1 ("Detail: tonal balance in third-octaves");
    {
        const size_t n3 = std::min (A.front().profile.thirds.size(), B.front().profile.thirds.size());
        auto& t = d.table ({ "Band", nA + " (dB)", nB + " (dB)", nB + " - " + nA }, { 1, 1, 1, 1 });
        for (size_t k = 0; k < n3; ++k)
        {
            auto g = [k] (const AudioProfile& p) { return k < p.thirds.size() ? (double) p.thirds[k].relDb : -120.0; };
            const double a = stat (A, g).mean, b = stat (B, g).mean;
            t.rows.push_back ({ hz (A.front().profile.thirds[k].centre), f (a), f (b), f (b - a, 1, true) });
            t.rowStyle.push_back (std::abs (b - a) >= 4.0 && a > -100.0 && b > -100.0 ? 3 : 0);
        }
    }

    d.h1 ("About these measurements");
    d.small ("Each reference is measured from the whole file: loudness and true peak follow ITU-R BS.1770-4 / EBU R128, PSR is sampled every 100 ms from 3-second windows, "
             "and spectrum, width and correlation come from 8192-point FFTs. For a group of several tracks each figure is the average of its tracks, and a difference only counts as clear "
             "when it is bigger than half the spread inside the groups. Integrated loudness averages the whole track, so a long quiet intro lowers it even when the drops are as loud - "
             "compare the loudest 5% for the drops.");
    return d;
}

} // namespace refdeck
