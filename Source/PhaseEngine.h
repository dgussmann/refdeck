#pragma once
#include <cstring>
#include <algorithm>
// Background thread for the Phasing page: reads RefDeck Send audio from the shared bus, lines the tracks up and feeds
// the track-against-track analysis. Also talks to the RefDeck Setup script in Live (which places and removes the
// sends and reports track faders) through two small JSON files in ~/Library/Application Support/RefDeck.

#include <JuceHeader.h>
#include "Bus/BusReader.h"
#include "Dsp/Phasing.h"
#include "Dsp/Lanes.h"
#include "Dsp/Sources.h"
#include <set>

class PhaseEngine : public juce::Thread
{
public:
    PhaseEngine() : juce::Thread ("RefDeck phasing") {}
    ~PhaseEngine() override { stopThread (3000); }

    std::function<double()> getSampleRate;
    std::function<double()> getBpm;
    std::function<int()> getTimeSigNum, getTimeSigDen;

    std::atomic<bool> paused { false };

    // ---- track lanes: whole-song loudness timelines per send (and Main, fed by the processor) ----
    refdeck::LaneStore* lanes = nullptr;
    std::function<void (refdeck::LaneStore&)> drainMainLanes;
    std::atomic<bool> lanesPaused { false };

    // ---- Spectrum page "Sources" overlay: per-send power spectra (only measured while the overlay is open) ----
    refdeck::SourceStore* sources = nullptr;
    std::atomic<bool> sourcesActive { false };

    // Clears the phasing measurements and the findings at once (the page and the mix report stop showing them right away);
    // the analysis thread empties its accumulators on its next pass.
    void reset()
    {
        { const juce::ScopedLock sl (lock); doc.reset(); found.clear(); }
        measuredSeconds.store (0.0);
        resetRequested.store (true); notify();
    }
    double analysedSeconds() const { return measuredSeconds.load(); }
    int sendsLive() const { return liveSends.load(); }   // sends with fresh audio
    int sendsInStep() const { return usedSends.load(); } // how many of them the last analysis blocks could line up

    std::shared_ptr<refdeck::Document> document() { const juce::ScopedLock sl (lock); return doc; }
    std::vector<refdeck::ReportFinding> findings() { const juce::ScopedLock sl (lock); return found; }

    struct SendInfo { juce::String name; bool sending = false; };
    std::vector<SendInfo> sends() { const juce::ScopedLock sl (lock); return sendList; }
    bool busAvailable() const { return busOk.load(); }

    // ---- RefDeck Setup (Live script) ----
    static juce::File supportDir()
    {
        return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Application Support").getChildFile ("RefDeck");
    }
    static juce::File commandFile() { return supportDir().getChildFile ("setup-command.json"); }
    static juce::File statusFile()  { return supportDir().getChildFile ("setup-status.json"); }

    void requestSetup (const juce::String& action, bool skipMuted, bool skipEmpty, bool includeGroups = false)
    {
        supportDir().createDirectory();
        auto* o = new juce::DynamicObject();
        o->setProperty ("seq", (juce::int64) juce::Time::currentTimeMillis());
        o->setProperty ("action", action);
        o->setProperty ("skipMuted", skipMuted);
        o->setProperty ("skipEmpty", skipEmpty);
        o->setProperty ("includeGroups", includeGroups);
        o->setProperty ("sendName", "RefDeck Send");
        commandFile().replaceWithText (juce::JSON::toString (juce::var (o)));
    }

    // what the script last reported (empty var if it never ran)
    juce::var setupStatus() { const juce::ScopedLock sl (lock); return status; }
    bool setupScriptAlive()
    {
        const juce::ScopedLock sl (lock);
        const auto alive = (juce::int64) status.getProperty ("alive", 0);
        return alive > 0 && juce::Time::currentTimeMillis() - alive * 1000 < 6000;
    }

    void run() override
    {
        refdeck::bus::Mapping map;
        busOk.store (map.get() != nullptr);
        refdeck::bus::Reader reader (map.get());
        refdeck::PhaseAnalyser analyser;
        double preparedRate = 0;
        juce::int64 lastDoc = 0, lastStatus = 0;
        std::map<std::string, double> fader;      // track name -> fader dB, from the setup script
        std::set<std::string> muted, groups;
        std::map<std::string, std::string> parentOf;
        bool volumesKnown = false;
        std::vector<refdeck::PhaseTrack> tracks;
        std::vector<const float*> blocks;
        std::vector<refdeck::LaneFrameBuilder> laneBuild ((size_t) refdeck::bus::kSlots);
        std::vector<uint64_t> laneOwner ((size_t) refdeck::bus::kSlots, 0);
        std::vector<int64_t> laneDone ((size_t) refdeck::bus::kSlots, INT64_MIN);
        std::vector<refdeck::SourceSpectrumBuilder> srcBuild ((size_t) refdeck::bus::kSlots);
        std::vector<uint64_t> srcOwner ((size_t) refdeck::bus::kSlots, 0);
        std::vector<int64_t> srcDone ((size_t) refdeck::bus::kSlots, INT64_MIN);

        while (! threadShouldExit())
        {
            const double sr = getSampleRate ? getSampleRate() : 48000.0;
            if (sr > 0 && std::abs (sr - preparedRate) > 1.0) { analyser.prepare (sr); preparedRate = sr; reader.resetCursor(); }
            if (resetRequested.exchange (false)) { analyser.reset(); reader.resetCursor(); lastDoc = 0; }

            reader.poll();
            if (lanes != nullptr)
            {
                if (drainMainLanes) drainMainLanes (*lanes);
                if (! lanesPaused.load()) feedLanes (reader, laneBuild, laneOwner, laneDone, fader);
            }
            if (sources != nullptr && sourcesActive.load()) feedSources (reader, srcBuild, srcOwner, srcDone, fader);
            else std::fill (srcOwner.begin(), srcOwner.end(), 0);   // start clean when the overlay opens again
            if (! paused.load())
            {
                reader.frames (analyser.frameSize(), analyser.hop(), [&] (int64_t songPos, const std::vector<int>& idx, const std::vector<const float*>& ptr)
                {
                    tracks.clear(); blocks.clear();
                    for (size_t k = 0; k < idx.size(); ++k)
                    {
                        const auto& t = reader.track (idx[k]);
                        if (muted.count (t.name) != 0) continue;            // a muted track can't cancel anything
                        // a group is its tracks' sum: measured too, the report compares it only with tracks outside it
                        if (isPreName (t.name)) continue;                   // a Pre send is the same track before its devices
                        auto it = fader.find (t.name);
                        tracks.push_back ({ t.owner, t.name, it != fader.end() ? it->second : 0.0 });
                        blocks.push_back (ptr[k]);
                    }
                    if (tracks.size() >= 2) analyser.addFrame ((double) songPos / sr, tracks, blocks);
                });
                liveSends.store (reader.liveCount()); usedSends.store (reader.usedCount());
            }

            const auto now = juce::Time::currentTimeMillis();
            if (now - lastStatus > 1000)
            {
                lastStatus = now;
                juce::var st;
                if (statusFile().existsAsFile()) st = juce::JSON::parse (statusFile());
                fader.clear(); muted.clear(); groups.clear(); parentOf.clear(); volumesKnown = false;
                std::map<std::string, std::pair<int, int>> muteCount;   // name -> (muted, all): Live allows two tracks with one name
                if (auto* arr = st.getProperty ("tracks", {}).getArray())
                    for (auto& t : *arr)
                    {
                        const auto name = t.getProperty ("name", "").toString().toStdString();
                        if (t.hasProperty ("volumeDb")) { fader[name] = (double) t.getProperty ("volumeDb", 0.0); volumesKnown = true; }
                        auto& mc = muteCount[name]; ++mc.second;
                        if ((bool) t.getProperty ("muted", false)) ++mc.first;
                        if ((bool) t.getProperty ("isGroup", false)) groups.insert (name);
                        parentOf[name] = t.getProperty ("group", "").toString().toStdString();
                    }
                for (auto& [n, mc] : muteCount) if (mc.first > 0 && mc.first == mc.second) muted.insert (n);   // muted only if every track of that name is
                if (lanes != nullptr && ! parentOf.empty())
                    lanes->markStale ([&parentOf] (const std::string& laneName) { return parentOf.count (laneName) != 0 || parentOf.count (baseTrackName (laneName)) != 0; });
                if (lanes != nullptr && ! parentOf.empty())
                {
                    const auto names = laneNames (reader);
                    for (int i = 0; i < refdeck::bus::kSlots; ++i)
                    {
                        const auto& t = reader.track (i);
                        if (t.owner == 0 || names[(size_t) i].empty()) continue;
                        const auto base = isPreName (t.name) ? t.name.substr (0, t.name.size() - 6) : t.name;
                        auto it = parentOf.find (base);
                        if (it != parentOf.end()) lanes->setMeta (names[(size_t) i], groups.count (base) != 0, it->second, muted.count (base) != 0);
                    }
                }
                if (sources != nullptr && ! parentOf.empty())
                {
                    const auto names = laneNames (reader);
                    for (int i = 0; i < refdeck::bus::kSlots; ++i)
                    {
                        const auto& t = reader.track (i);
                        if (t.owner == 0 || names[(size_t) i].empty()) continue;
                        const auto base = isPreName (t.name) ? t.name.substr (0, t.name.size() - 6) : t.name;
                        auto it = parentOf.find (base);
                        if (it != parentOf.end()) sources->setMeta (names[(size_t) i], groups.count (base) != 0, it->second, muted.count (base) != 0);
                    }
                }
                std::vector<SendInfo> list;
                const auto nowB = refdeck::bus::nowMs();
                for (int i = 0; i < refdeck::bus::kSlots; ++i)
                {
                    const auto& t = reader.track (i);
                    if (t.owner != 0 && t.connected (nowB)) list.push_back ({ juce::String::fromUTF8 (t.name.c_str()), t.live (nowB) });
                }
                const juce::ScopedLock sl (lock);
                status = st; sendList = std::move (list);
            }
            if (now - lastDoc > 2000)
            {
                lastDoc = now;
                refdeck::PhaseDocOptions o;
                o.bpm = getBpm ? getBpm() : 0;
                o.timeSigNum = getTimeSigNum ? getTimeSigNum() : 4;
                o.timeSigDen = getTimeSigDen ? getTimeSigDen() : 4;
                { const juce::ScopedLock sl (lock); o.sendsConnected = (int) sendList.size(); }
                o.volumesKnown = volumesKnown;
                o.parentOf = parentOf;
                o.groupsTotal = (int) groups.size();
                {
                    std::set<std::string> sendNames;
                    for (int i = 0; i < refdeck::bus::kSlots; ++i) if (reader.track (i).owner != 0) sendNames.insert (reader.track (i).name);
                    for (auto& g : groups) if (sendNames.count (g) != 0) ++o.groupsMeasured;
                }
                std::vector<refdeck::ReportFinding> fnd;
                auto d = std::make_shared<refdeck::Document> (analyser.document (o, &fnd));
                const juce::ScopedLock sl (lock);
                if (resetRequested.load()) continue;   // a clear came in while this was being built: drop it
                doc = d; found = std::move (fnd);
                measuredSeconds.store (analyser.analysedSeconds());
            }
            wait (20);
        }
    }

public:
    // a lane's Live track name: without " [pre]", " (track)" or the " (2)" RefDeck adds when two tracks share a name
    static std::string baseTrackName (std::string n)
    {
        auto cut = [&n] (const char* suf) { const size_t k = std::strlen (suf); if (n.size() > k && n.compare (n.size() - k, k, suf) == 0) { n.resize (n.size() - k); return true; } return false; };
        cut (" [pre]");
        if (! cut (" (track)") && n.size() > 4 && n.back() == ')')
        {
            const size_t open = n.rfind (" (");
            if (open != std::string::npos && open + 2 < n.size() - 1
                && std::all_of (n.begin() + (long) open + 2, n.end() - 1, [] (char c) { return c >= '0' && c <= '9'; }))
                n.resize (open);
        }
        return n;
    }
    static bool isPreName (const std::string& n) { return n.size() > 6 && n.compare (n.size() - 6, 6, " [pre]") == 0; }
private:
    // unique lane names (two tracks can share a name in Live), in slot order
    static std::vector<std::string> laneNames (const refdeck::bus::Reader& reader)
    {
        std::vector<std::string> out ((size_t) refdeck::bus::kSlots);
        std::map<std::string, int> seen;
        for (int i = 0; i < refdeck::bus::kSlots; ++i)
        {
            const auto& t = reader.track (i);
            if (t.owner == 0) continue;
            std::string n = t.name.empty() ? "Send " + std::to_string (i + 1) : t.name;
            if (n == refdeck::LaneStore::kMainName) n += " (track)";
            const int k = ++seen[n];
            out[(size_t) i] = k == 1 ? n : n + " (" + std::to_string (k) + ")";
        }
        return out;
    }

    void feedLanes (const refdeck::bus::Reader& reader, std::vector<refdeck::LaneFrameBuilder>& build,
                    std::vector<uint64_t>& owner, std::vector<int64_t>& done, const std::map<std::string, double>& fader)
    {
        const auto names = laneNames (reader);
        const auto now = refdeck::bus::nowMs();
        for (int i = 0; i < refdeck::bus::kSlots; ++i)
        {
            const auto& t = reader.track (i);
            auto& b = build[(size_t) i];
            if (t.owner == 0 || t.sampleRate <= 0) { owner[(size_t) i] = 0; continue; }
            if (owner[(size_t) i] != t.owner || std::abs (b.sampleRate() - t.sampleRate) > 0.5)
            {
                b.prepare (t.sampleRate); owner[(size_t) i] = t.owner; done[(size_t) i] = INT64_MIN;
            }
            if (t.base < 0 || t.data.empty()) continue;
            const int64_t end = t.base + (int64_t) t.data.size();
            int64_t start = done[(size_t) i];
            if (start < t.base || start > end) start = t.base;      // first time, a gap, or the song jumped back
            if (start >= end) continue;
            // the send sits before the track's fader: apply the fader when the Live script reports it
            const auto f = fader.find (isPreName (t.name) ? t.name.substr (0, t.name.size() - 6) : t.name);
            const double g = f != fader.end() ? std::pow (10.0, f->second / 20.0) : 1.0;
            const auto& name = names[(size_t) i];
            const uint32_t colour = t.colour;
            b.push (t.data.data() + (start - t.base), nullptr, (int) (end - start), start, [&] (int64_t idx, refdeck::LaneFrame fr)
            {
                if (g != 1.0)
                {
                    fr.peak *= (float) g;
                    const float g2 = (float) (g * g);
                    fr.energyK *= g2; fr.energy *= g2; for (auto& v : fr.band) v *= g2;
                }
                lanes->add (name, idx, fr, colour, false, now);
            });
            done[(size_t) i] = end;
        }
    }

    void feedSources (const refdeck::bus::Reader& reader, std::vector<refdeck::SourceSpectrumBuilder>& build,
                      std::vector<uint64_t>& owner, std::vector<int64_t>& done, const std::map<std::string, double>& fader)
    {
        const auto names = laneNames (reader);
        const auto now = refdeck::bus::nowMs();
        for (int i = 0; i < refdeck::bus::kSlots; ++i)
        {
            const auto& t = reader.track (i);
            auto& b = build[(size_t) i];
            if (t.owner == 0 || t.sampleRate <= 0) { owner[(size_t) i] = 0; continue; }
            if (owner[(size_t) i] != t.owner || std::abs (b.sampleRate() - t.sampleRate) > 0.5)
            {
                b.prepare (t.sampleRate); owner[(size_t) i] = t.owner; done[(size_t) i] = INT64_MIN;
            }
            if (t.base < 0 || t.data.empty()) continue;
            const int64_t end = t.base + (int64_t) t.data.size();
            int64_t start = done[(size_t) i];
            if (start < t.base || start > end) { start = t.base; b.clear(); }   // first time, a gap, or the song jumped
            if (start >= end) continue;
            const auto f = fader.find (isPreName (t.name) ? t.name.substr (0, t.name.size() - 6) : t.name);
            const double g2 = f != fader.end() ? std::pow (10.0, f->second / 10.0) : 1.0;
            const auto& name = names[(size_t) i];
            b.push (t.data.data() + (start - t.base), (int) (end - start), [&] (std::vector<double>& p)
            {
                if (g2 != 1.0) for (auto& v : p) v *= g2;
                sources->add (name, p, b.binHz(), b.frameSeconds(), now);
            });
            done[(size_t) i] = end;
        }
    }

    juce::CriticalSection lock;
    std::shared_ptr<refdeck::Document> doc;
    std::vector<refdeck::ReportFinding> found;
    std::vector<SendInfo> sendList;
    juce::var status;
    std::atomic<bool> resetRequested { false }, busOk { false };
    std::atomic<double> measuredSeconds { 0.0 };
    std::atomic<int> liveSends { 0 }, usedSends { 0 };
};
