#pragma once
// "Copy for Claude": turns RefDeck's measurements into one Markdown text the user pastes into a Claude chat.
// It carries more than the on-screen report: per-track numbers from the Lanes page (loudness, peaks, crest factor,
// hit crest, share of the loudness / of the body between hits / of the peaks), a bar-by-bar timeline of the main
// output, the Live track list (faders, mutes, groups) and the rule-based report itself, with a short guide to the
// metrics so the reader can reason with them. Plain C++ so it can be tested without JUCE.

#include "Report.h"
#include "Lanes.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <vector>

namespace refdeck
{

namespace brief
{
    inline std::string num (double v, int dec = 1)
    {
        if (! std::isfinite (v) || v <= -99.0) return "-";
        char b[32]; std::snprintf (b, sizeof b, "%.*f", dec, v); return b;
    }
    inline std::string pc (double share) { return share > 0.0005 ? num (share * 100.0, 0) + "%" : "-"; }
    inline std::string cell (std::string s)
    {
        for (auto& c : s) if (c == '\n' || c == '\r') c = ' ';
        std::string o; for (char c : s) { if (c == '|') o += "\\|"; else o += c; }
        return o;
    }
    inline std::string row (const std::vector<std::string>& v)
    {
        std::string s = "|"; for (auto& c : v) s += " " + cell (c) + " |"; return s + "\n";
    }
    inline std::string headerRow (const std::vector<std::string>& v)
    {
        std::string s = row (v) + "|"; for (size_t i = 0; i < v.size(); ++i) s += " --- |"; return s + "\n";
    }
}

// A report Document as Markdown (headings, paragraphs, bullets, tables)
inline std::string documentToMarkdown (const Document& doc, int headingShift = 0)
{
    std::string out;
    const std::string h (1 + headingShift, '#');
    bool inList = false;
    for (auto& b : doc.blocks)
    {
        if (inList && b.type != DocBlock::Bullet) out += "\n";   // a blank line closes a bullet list
        inList = b.type == DocBlock::Bullet;
        switch (b.type)
        {
            case DocBlock::Title:      out += h + " " + b.text + "\n\n"; break;
            case DocBlock::Heading:    out += h + "# " + b.text + "\n\n"; break;
            case DocBlock::SubHeading: out += h + "## " + b.text + "\n\n"; break;
            case DocBlock::Paragraph:  out += b.text + "\n\n"; break;
            case DocBlock::Small:      out += "_" + b.text + "_\n\n"; break;
            case DocBlock::Bullet:     out += "- " + b.text + "\n"; break;
            case DocBlock::Table:
            {
                if (! b.header.empty()) out += brief::headerRow (b.header);
                for (auto& r : b.rows) out += brief::row (r);
                out += "\n";
                break;
            }
        }
    }
    return out;
}

struct BriefTrack { std::string name, group; double faderDb = 0; bool hasFader = false, muted = false, isGroup = false; };

struct BriefOptions
{
    std::string dateText;
    double bpm = 0; int timeSigNum = 4, timeSigDen = 4;
    float psrTarget = 8.0f;
    double mixSeconds = 0;
    std::vector<std::string> referenceNames;
    std::vector<BriefTrack> liveTracks;   // from the RefDeck Setup script in Live (empty when it isn't running)
    int sendsConnected = -1;              // RefDeck Sends connected now (-1 = unknown)
    bool lanesPaused = false;
};

// The whole text to paste into Claude. `report` is the rule-based report already built for the same data.
inline std::string buildClaudeBrief (const Document& report, const LaneStore& lanes, const BriefOptions& o)
{
    using namespace brief;
    std::string s;
    s += "# RefDeck mix analysis - for Claude\n\n";
    s += "I'm mixing a club track in Ableton Live. Below is RefDeck's analysis of my mix against my reference tracks: measured numbers, "
         "per-track data and RefDeck's own rule-based recommendations. Please review it like an experienced mix and mastering engineer: "
         "work out what actually limits the mix, explain how the issues interact, and give me a short, prioritised list of concrete fixes "
         "(which track or bus, which device, roughly what settings). RefDeck's rule-based recommendations are included as suggestions to check, "
         "not as facts - say where you disagree. Don't suggest anything the numbers don't support.\n\n";

    s += "## How to read the numbers\n\n";
    s += "- LUFS: loudness (integrated = whole song; short-term = 3 s window; momentary = 400 ms). dBFS / dBTP: sample / true peak.\n"
         "- PSR (peak-to-short-term loudness ratio, dB): how far the peaks stick out above the loudness around them. Lower = denser and more limited. "
         "'PSR in the drops' uses only the loud sections; the whole-song figure is pulled up by quiet intros and breakdowns.\n"
         "- PLR (dB): true peak minus integrated loudness. Crest factor (dB): peak minus RMS.\n"
         "- Hit crest (dB): median peak-to-RMS of a track's hits. Short unprocessed drums read about 12-18 dB; a clipped, limited or saturated drum about 4-9 dB, and so does a long sub-heavy kick even unprocessed.\n"
         "- Share of loudness / of the body / of the peaks: each track's part of the main output's loudness, of the energy between the hits, "
         "and of the hits that reach the top of the main output (RefDeck Send on each track, measured in RefDeck).\n"
         "- Loudness range (LU): spread between quiet and loud sections.\n\n";

    s += "## Session\n\n";
    if (! o.dateText.empty()) s += "- Analysed: " + o.dateText + "\n";
    if (o.bpm > 0) s += "- Tempo: " + num (o.bpm, 2) + " BPM, " + std::to_string (o.timeSigNum) + "/" + std::to_string (o.timeSigDen) + "\n";
    if (o.mixSeconds > 0) s += "- Mix analysed: " + num (o.mixSeconds / 60.0, 1) + " min of playback\n";
    s += "- PSR target set in RefDeck: " + num (o.psrTarget) + " dB\n";
    if (! o.referenceNames.empty())
    {
        s += "- References (" + std::to_string (o.referenceNames.size()) + "): ";
        for (size_t i = 0; i < o.referenceNames.size(); ++i) s += (i ? ", " : "") + o.referenceNames[i];
        s += "\n";
    }
    s += "\n";

    if (! o.liveTracks.empty())
    {
        s += "## Live tracks (from the RefDeck Setup script)\n\n";
        s += headerRow ({ "Track", "Group track?", "In group", "Fader (dB)", "Muted" });
        for (auto& t : o.liveTracks)
            s += row ({ t.name, t.isGroup ? "yes" : "", t.group, t.hasFader ? num (t.faderDb) : "-", t.muted ? "muted" : "" });
        s += "\n";
    }

    // ---- lanes: main output timeline and per-track numbers ----
    const auto info = lanes.list();
    std::string mainName;
    for (auto& i : info) if (i.isMain) mainName = i.name;
    // the song as played now: up to the main output's last captured bar (old bars of other lanes don't stretch it)
    const double extent = mainName.empty() ? lanes.extentSec() : lanes.extentSec (mainName);
    const double beatsPerBar = o.timeSigNum * 4.0 / std::max (1, o.timeSigDen);
    const double barSec = o.bpm > 0 ? beatsPerBar * 60.0 / o.bpm : 0.0;
    auto barOf = [&] (double sec) { return barSec > 0 ? (int) std::floor (sec / barSec) + 1 : 0; };

    if (! mainName.empty() && extent > 5.0)
    {
        s += "## Main output, section by section\n\n";
        const double step = barSec > 0 ? 8.0 * barSec : 15.0;
        s += headerRow ({ barSec > 0 ? "Bars" : "Time", "Loudness (LUFS)", "Max short-term (LUFS)", "Peak (dBFS)", "PSR median (dB)", "Sub / Low / Mid / High" });
        for (double t = 0; t < extent; t += step)
        {
            const auto st = lanes.stats (mainName, t, std::min (extent, t + step), o.psrTarget);
            if (! st.valid || st.seconds < 1.0) continue;
            const std::string when = barSec > 0 ? std::to_string (barOf (t)) + "-" + std::to_string (barOf (std::min (extent, t + step) - 0.001))
                                                : num (t, 0) + "-" + num (std::min (extent, t + step), 0) + " s";
            std::string bands; for (int b = 0; b < kLaneBands; ++b) bands += (b ? " / " : "") + pc (st.bandShare[b]);
            s += row ({ when, num (st.loudness), num (st.maxShortTerm), num (st.peakDb), num (st.psrMedian), bands });
        }
        s += "\n";
    }

    std::vector<LaneStore::Info> tracks;
    int mutedLeftOut = 0, staleLeftOut = 0;
    for (auto& i : info)
        if (! i.isMain && ! i.isRef && i.capturedSec > 1.0 && i.name.find (" [pre]") == std::string::npos)
        {
            if (i.stale) { ++staleLeftOut; continue; }            // no longer in the Live set
            if (i.muted) { ++mutedLeftOut; continue; }            // muted in Live: it never reaches the main output
            tracks.push_back (i);
        }
    if (! tracks.empty() && extent > 5.0)
    {
        if (mutedLeftOut > 0)
            s += "_" + std::to_string (mutedLeftOut) + " muted track" + (mutedLeftOut == 1 ? " is" : "s are") + " left out of the tables below: "
                 "a muted track never reaches the main output, even though its RefDeck Send still measures it._\n\n";
        if (staleLeftOut > 0)
            s += "_" + std::to_string (staleLeftOut) + " recorded track" + (staleLeftOut == 1 ? " is" : "s are") + " left out because no track of that name "
                 "is in the Live set now (recorded from an earlier version of the set)._\n\n";
        auto shares = [&] (double t0, double t1, LaneBreakdownMode m)
        {
            std::map<std::string, float> v;
            const auto bd = lanes.breakdown (t0, t1, 1, m, LaneLevel::Tracks);
            for (size_t k = 0; k < bd.names.size() && k < bd.total.size(); ++k) v[bd.names[k]] = bd.total[k];
            return v;
        };
        auto table = [&] (double t0, double t1, bool withHitCrest)
        {
            const auto con = shares (t0, t1, LaneBreakdownMode::Contribution);
            const auto body = shares (t0, t1, LaneBreakdownMode::Body);
            const auto pk = shares (t0, t1, LaneBreakdownMode::Peaks);
            struct R { std::string name, group; LaneStats st; float c, b, p, hc; bool isGroup; };
            std::vector<R> rows;
            for (auto& i : tracks)
            {
                auto get = [&] (const std::map<std::string, float>& m) { auto it = m.find (i.name); return it == m.end() ? 0.0f : it->second; };
                rows.push_back ({ i.name, i.parent, lanes.stats (i.name, t0, t1, o.psrTarget), get (con), get (body), get (pk),
                                  withHitCrest ? lanes.hitCrest (i.name) : 0.0f, i.isGroup });
            }
            std::sort (rows.begin(), rows.end(), [] (const R& a, const R& b) { return a.c > b.c; });
            std::string t = headerRow ({ "Track", "Group", "Loudness (LUFS)", "Peak (dBFS)", "PSR median (dB)", "Crest (dB)", "Hit crest (dB)",
                                         "Share of loudness", "Share of body", "Share of peaks", "Sub / Low / Mid / High" });
            for (auto& r : rows)
            {
                if (! r.st.valid) continue;
                std::string bands; for (int b = 0; b < kLaneBands; ++b) bands += (b ? " / " : "") + pc (r.st.bandShare[b]);
                t += row ({ r.name + (r.isGroup ? " (group)" : ""), r.group, num (r.st.loudness), num (r.st.peakDb), num (r.st.psrMedian), num (r.st.crest),
                            r.hc > 0 ? num (r.hc) : "-", r.isGroup ? "-" : pc (r.c), r.isGroup ? "-" : pc (r.b), r.isGroup ? "-" : pc (r.p), bands });
            }
            return t + "\n";
        };
        s += "## Tracks over the whole song\n\n";
        s += table (0.0, extent, true);
        if (! mainName.empty())
        {
            std::vector<std::string> names; for (auto& i : tracks) if (! i.isGroup) names.push_back (i.name);
            const double at = lanes.loudestStretchCovered (mainName, 30.0, names);
            if (at >= 0)
            {
                s += "## Tracks in the loudest 30 seconds (" + (barSec > 0 ? "bars " + std::to_string (barOf (at)) + "-" + std::to_string (barOf (at + 30.0 - 0.001))
                                                                           : num (at, 0) + "-" + num (at + 30.0, 0) + " s") + ")\n\n";
                s += table (at, at + 30.0, false);
            }
        }
    }
    else
    {
        std::string why = o.lanesPaused ? "Lanes recording is paused (Lanes page > Record)."
                        : o.sendsConnected > 0 ? std::to_string (o.sendsConnected) + " RefDeck Sends are connected, but no track lanes have been recorded yet - play the song."
                        : "Put RefDeck Send on the tracks (Phasing page > Add sends to tracks) and play the song to include it.";
        s += "_No per-track data: " + why + "_\n\n";
    }

    s += "## RefDeck's report (rule-based)\n\n";
    s += documentToMarkdown (report, 2);
    return s;
}

} // namespace refdeck
