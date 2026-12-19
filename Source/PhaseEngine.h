#pragma once
// Background thread for the Phasing page: reads RefDeck Send audio from the shared bus, lines the tracks up and feeds
// the track-against-track analysis. Also talks to the RefDeck Setup script in Live (which places and removes the
// sends and reports track faders) through two small JSON files in ~/Library/Application Support/RefDeck.

#include <JuceHeader.h>
#include "Bus/BusReader.h"
#include "Dsp/Phasing.h"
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

    void reset() { resetRequested.store (true); notify(); }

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

    void requestSetup (const juce::String& action, bool skipMuted, bool skipEmpty)
    {
        supportDir().createDirectory();
        auto* o = new juce::DynamicObject();
        o->setProperty ("seq", (juce::int64) juce::Time::currentTimeMillis());
        o->setProperty ("action", action);
        o->setProperty ("skipMuted", skipMuted);
        o->setProperty ("skipEmpty", skipEmpty);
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
        std::set<std::string> muted;
        bool volumesKnown = false;
        std::vector<refdeck::PhaseTrack> tracks;
        std::vector<const float*> blocks;

        while (! threadShouldExit())
        {
            const double sr = getSampleRate ? getSampleRate() : 48000.0;
            if (sr > 0 && std::abs (sr - preparedRate) > 1.0) { analyser.prepare (sr); preparedRate = sr; reader.resetCursor(); }
            if (resetRequested.exchange (false)) { analyser.reset(); reader.resetCursor(); }

            reader.poll();
            if (! paused.load())
            {
                reader.frames (analyser.frameSize(), analyser.hop(), [&] (int64_t songPos, const std::vector<int>& idx, const std::vector<const float*>& ptr)
                {
                    tracks.clear(); blocks.clear();
                    for (size_t k = 0; k < idx.size(); ++k)
                    {
                        const auto& t = reader.track (idx[k]);
                        if (muted.count (t.name) != 0) continue;            // a muted track can't cancel anything
                        auto it = fader.find (t.name);
                        tracks.push_back ({ t.owner, t.name, it != fader.end() ? it->second : 0.0 });
                        blocks.push_back (ptr[k]);
                    }
                    if (tracks.size() >= 2) analyser.addFrame ((double) songPos / sr, tracks, blocks);
                });
            }

            const auto now = juce::Time::currentTimeMillis();
            if (now - lastStatus > 1000)
            {
                lastStatus = now;
                juce::var st;
                if (statusFile().existsAsFile()) st = juce::JSON::parse (statusFile());
                fader.clear(); muted.clear(); volumesKnown = false;
                if (auto* arr = st.getProperty ("tracks", {}).getArray())
                    for (auto& t : *arr)
                    {
                        const auto name = t.getProperty ("name", "").toString().toStdString();
                        if (t.hasProperty ("volumeDb")) { fader[name] = (double) t.getProperty ("volumeDb", 0.0); volumesKnown = true; }
                        if ((bool) t.getProperty ("muted", false)) muted.insert (name);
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
                std::vector<refdeck::ReportFinding> fnd;
                auto d = std::make_shared<refdeck::Document> (analyser.document (o, &fnd));
                const juce::ScopedLock sl (lock);
                doc = d; found = std::move (fnd);
            }
            wait (20);
        }
    }

private:
    juce::CriticalSection lock;
    std::shared_ptr<refdeck::Document> doc;
    std::vector<refdeck::ReportFinding> found;
    std::vector<SendInfo> sendList;
    juce::var status;
    std::atomic<bool> resetRequested { false }, busOk { false };
};
