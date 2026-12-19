#pragma once
#include <set>
#include <map>
#include <JuceHeader.h>
#include <functional>
#include <map>
#include <mutex>
#include "RefTrack.h"
#include "Dsp/Report.h"

// Audio thread -> report engine: the mix exactly as it reaches RefDeck (before any match gain), in blocks,
// each with the song position of its first sample so problem moments can be reported as song times / bars.
class ReportCapture
{
public:
    static constexpr int kSize = 1 << 18, kMarks = 8192;
    ReportCapture() : audio (kSize), marks (kMarks) { buf.setSize (2, kSize); markBuf.resize ((size_t) kMarks); }

    // audio thread; drops the block (rather than half of it) when the reader has fallen behind
    void push (const float* L, const float* R, int n, double hostSec)
    {
        if (n <= 0) return;
        if (audio.getFreeSpace() < n || marks.getFreeSpace() < 1) { dropped.store (true); return; }
        int s1, n1, s2, n2;
        audio.prepareToWrite (n, s1, n1, s2, n2);
        if (n1 > 0) { buf.copyFrom (0, s1, L, n1); buf.copyFrom (1, s1, R, n1); }
        if (n2 > 0) { buf.copyFrom (0, s2, L + n1, n2); buf.copyFrom (1, s2, R + n1, n2); }
        audio.finishedWrite (n1 + n2);
        marks.prepareToWrite (1, s1, n1, s2, n2);
        markBuf[(size_t) (n1 > 0 ? s1 : s2)] = { n, hostSec };
        marks.finishedWrite (1);
    }

    // reader thread: one block at a time. Returns false when nothing is waiting.
    bool pull (std::vector<float>& L, std::vector<float>& R, int& n, double& hostSec)
    {
        if (marks.getNumReady() < 1) return false;
        int s1, n1, s2, n2;
        marks.prepareToRead (1, s1, n1, s2, n2);
        const Mark m = markBuf[(size_t) (n1 > 0 ? s1 : s2)];
        marks.finishedRead (1);
        n = m.n; hostSec = m.hostSec;
        if ((int) L.size() < n) { L.resize ((size_t) n); R.resize ((size_t) n); }
        audio.prepareToRead (n, s1, n1, s2, n2);
        if (n1 > 0) { juce::FloatVectorOperations::copy (L.data(), buf.getReadPointer (0, s1), n1); juce::FloatVectorOperations::copy (R.data(), buf.getReadPointer (1, s1), n1); }
        if (n2 > 0) { juce::FloatVectorOperations::copy (L.data() + n1, buf.getReadPointer (0, s2), n2); juce::FloatVectorOperations::copy (R.data() + n1, buf.getReadPointer (1, s2), n2); }
        audio.finishedRead (n1 + n2);
        n = n1 + n2;
        return true;
    }

    std::atomic<bool> dropped { false };

private:
    struct Mark { int n = 0; double hostSec = -1.0; };
    juce::AbstractFifo audio, marks;
    juce::AudioBuffer<float> buf;
    std::vector<Mark> markBuf;
};

// Background thread: builds the mix's profile from the capture, and a whole-file profile of every reference.
class ReportEngine : public juce::Thread
{
public:
    ReportEngine() : juce::Thread ("RefDeck report") {}
    ~ReportEngine() override { stopThread (4000); }

    ReportCapture capture;
    std::atomic<bool> captureEnabled { true };

    // set by the processor before startThread()
    std::function<std::vector<RefTrackPtr>()> getTracks;
    std::function<TrackAudioPtr (const RefTrackPtr&)> getAudio;
    std::function<double()> getSampleRate;

    double mixSeconds() const { return mixSecs.load(); }
    void resetMix() { resetRequested.store (true); notify(); }

    refdeck::AudioProfile mixProfile()
    {
        std::lock_guard<std::mutex> lk (mixLock);
        return mix.finish();
    }

    struct RefStatus { int ready = 0, pending = 0; juce::String analysing; };
    RefStatus referenceStatus()
    {
        RefStatus s;
        std::lock_guard<std::mutex> lk (refLock);
        for (auto& t : getTracks())
        {
            if (t->state.load() == RefTrack::Failed) continue;
            auto it = refs.find (t->id);
            if (it != refs.end() && it->second.key == keyFor (t)) ++s.ready; else ++s.pending;
        }
        s.analysing = analysingName;
        return s;
    }

    bool hasProfile (int id)
    {
        std::lock_guard<std::mutex> lk (refLock);
        for (auto& t : getTracks())
            if (t->id == id) { auto it = refs.find (id); return it != refs.end() && it->second.key == keyFor (t) && it->second.profile.valid(); }
        return false;
    }

    // profiles of the references in list order (only the ones finished); selectedOnly picks one track id
    std::vector<refdeck::NamedProfile> referenceProfiles (int onlyId = -1)
    {
        std::vector<refdeck::NamedProfile> out;
        std::lock_guard<std::mutex> lk (refLock);
        for (auto& t : getTracks())
        {
            if (onlyId >= 0 && t->id != onlyId) continue;
            auto it = refs.find (t->id);
            if (it != refs.end() && it->second.key == keyFor (t) && it->second.profile.valid())
                out.push_back ({ t->name.toStdString(), it->second.profile, t->lengthSec.load() });
        }
        return out;
    }

    // profiles of the given references (by track id), in list order; tracks still analysing are left out
    std::vector<refdeck::NamedProfile> profilesFor (const std::set<int>& ids)
    {
        std::vector<refdeck::NamedProfile> out;
        std::lock_guard<std::mutex> lk (refLock);
        for (auto& t : getTracks())
        {
            if (ids.count (t->id) == 0) continue;
            auto it = refs.find (t->id);
            if (it != refs.end() && it->second.key == keyFor (t) && it->second.profile.valid())
                out.push_back ({ t->name.toStdString(), it->second.profile, t->lengthSec.load() });
        }
        return out;
    }

    // reference comparison: which group each reference is in (track id -> 1 = A, 2 = B), kept while the plugin is open
    std::map<int, int> compareGroups;
    juce::String compareNameA { "Group A" }, compareNameB { "Group B" };

    // the last report made (kept while the plugin is open, so it survives closing the window)
    std::shared_ptr<refdeck::Document> lastReport;
    juce::String lastReportInfo;

private:
    struct RefEntry { const void* key = nullptr; refdeck::AudioProfile profile; };
    // a reload (other sample rate, replaced file) makes new audio, so the old profile no longer counts
    const void* keyFor (const RefTrackPtr& t) const
    {
        if (t->state.load() != RefTrack::Ready || ! getAudio) return nullptr;
        return (const void*) getAudio (t).get();
    }

    void run() override
    {
        std::vector<float> L, R;
        while (! threadShouldExit())
        {
            drainCapture (L, R);
            if (! profileNextReference (L, R)) wait (40);
        }
    }

    void drainCapture (std::vector<float>& L, std::vector<float>& R)
    {
        const double sr = getSampleRate ? getSampleRate() : 0.0;
        if (resetRequested.exchange (false) || preparedRate <= 0.0 || (sr > 0 && std::abs (sr - preparedRate) > 0.5))
        {
            int n; double h;
            while (capture.pull (L, R, n, h)) {}
            std::lock_guard<std::mutex> lk (mixLock);
            preparedRate = sr > 0 ? sr : 48000.0;
            mix.prepare (preparedRate, true);
            mixSecs.store (0.0);
            capture.dropped.store (false);
        }
        int n; double h;
        int blocks = 0;
        while (blocks < 4096 && capture.pull (L, R, n, h))
        {
            std::lock_guard<std::mutex> lk (mixLock);
            if (captureEnabled.load()) mix.process (L.data(), R.data(), n, h);
            ++blocks;
        }
        if (blocks > 0) mixSecs.store (mix.analysedSeconds());
    }

    bool profileNextReference (std::vector<float>& L, std::vector<float>& R)
    {
        RefTrackPtr next;
        {
            std::lock_guard<std::mutex> lk (refLock);
            for (auto& t : getTracks())
            {
                if (t->state.load() != RefTrack::Ready) continue;
                auto it = refs.find (t->id);
                if (it == refs.end() || it->second.key != keyFor (t)) { next = t; break; }
            }
            if (next == nullptr) { analysingName.clear(); return false; }
            analysingName = next->name;
        }
        auto audio = getAudio ? getAudio (next) : nullptr;   // holding the shared_ptr keeps the audio alive while we read it
        const void* key = audio.get();
        if (audio == nullptr || audio->l == nullptr || audio->length <= 0) { std::lock_guard<std::mutex> lk (refLock); refs[next->id] = { key, {} }; return true; }
        refdeck::AudioProfile p;
        const bool done = refdeck::profileBuffer (audio->l, audio->r, audio->length, next->rate > 0 ? next->rate : 48000.0, p,
            [&] { drainCapture (L, R); return threadShouldExit() || next->state.load() != RefTrack::Ready || keyFor (next) != key; });
        std::lock_guard<std::mutex> lk (refLock);
        if (done) refs[next->id] = { key, std::move (p) };
        // drop entries of removed tracks
        std::vector<int> ids; for (auto& t : getTracks()) ids.push_back (t->id);
        for (auto it = refs.begin(); it != refs.end();)
            it = std::find (ids.begin(), ids.end(), it->first) == ids.end() ? refs.erase (it) : std::next (it);
        return true;
    }

    std::mutex mixLock, refLock;
    refdeck::ProfileBuilder mix;
    double preparedRate = 0.0;
    std::atomic<double> mixSecs { 0.0 };
    std::atomic<bool> resetRequested { false };
    std::map<int, RefEntry> refs;
    juce::String analysingName;
};
