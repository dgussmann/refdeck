#pragma once
#include <JuceHeader.h>
#include <atomic>
#include <memory>

// A reference's audio at the host sample rate: held in RAM, or streamed from a disk cache (memory-mapped,
// so only the part being played needs to be in memory and macOS can drop the rest at any time).
struct TrackAudio
{
    std::unique_ptr<juce::AudioBuffer<float>> ram;
    std::unique_ptr<juce::MemoryMappedFile> mapL, mapR;
    const float* l = nullptr;
    const float* r = nullptr;
    juce::int64 length = 0;
    bool streamed() const { return mapL != nullptr; }
    juce::int64 bytes() const { return length * 2 * (juce::int64) sizeof (float); }

    static juce::File cacheFolder()
    {
       #if JUCE_MAC
        auto d = juce::File ("~/Library/Caches/RefDeck");
       #else
        auto d = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("RefDeck Cache");
       #endif
        d.createDirectory();
        return d;
    }
};
using TrackAudioPtr = std::shared_ptr<TrackAudio>;   // the prefetch thread holds a copy while it reads

// One reference track at the host sample rate (in RAM or streamed from disk).
struct RefTrack
{
    enum State { Loading = 0, Ready = 1, Failed = 2 };

    juce::File file;
    juce::String name;
    int id = 0;

    // Written by the loader while holding the processor's track lock; read by the audio thread under that lock.
    TrackAudioPtr audio;
    double rate = 0.0;

    std::atomic<int> state { Loading };
    std::atomic<double> lengthSec { 0.0 };

    RefTrack()
    {
        cues[0].store (0.0);
        for (int i = 1; i < kCues; ++i) cues[i].store (-1.0);
    }

    // Per-track user settings (kept when you switch tracks)
    // Up to four cue markers (-1 = unused). cueSec is the active one: Cue mode restarts there, Sync lines it up.
    static constexpr int kCues = 4;
    std::atomic<double> cues[kCues];
    std::atomic<int> activeCue { 0 };
    std::atomic<double> cueSec { 0.0 };

    void setCue (int i, double sec)
    {
        if (i < 0 || i >= kCues) return;
        cues[i].store (sec);
        if (activeCue.load() == i) cueSec.store (std::max (0.0, sec));
    }
    bool selectCue (int i)
    {
        if (i < 0 || i >= kCues || cues[i].load() < 0.0) return false;
        activeCue.store (i);
        cueSec.store (cues[i].load());
        return true;
    }
    void deleteCue (int i)
    {
        if (i < 0 || i >= kCues) return;
        cues[i].store (i == 0 ? 0.0 : -1.0);   // cue 1 always exists (falls back to the start)
        if (activeCue.load() == i) { activeCue.store (0); cueSec.store (cues[0].load()); }
    }
    std::atomic<double> loopStartSec { 0.0 }, loopEndSec { 0.0 };
    std::atomic<bool> loopOn { false };
    std::atomic<float> matchGainDb { 0.0f };   // the track's gain: set by Match, or by hand (+-24 dB)
    std::atomic<int> playMode { 0 };            // this track's playback mode (PlayMode)

    // Storage: 0 = follow the global setting, 1 = keep in RAM, 2 = stream from disk
    std::atomic<int> storage { 0 };
    std::atomic<bool> cancelLoad { false };
    std::atomic<int> loadGeneration { 0 };     // set when the track is removed or the plugin closes

    // Sync mode start offset: either this track's own, or the shared Global offset
    std::atomic<bool> useGlobalSync { true };
    std::atomic<double> syncStartSec { 0.0 };

    // ---- loop tools ----
    bool hasLoopRegion() const
    {
        const double s = loopStartSec.load(), e = loopEndSec.load(), len = lengthSec.load();
        return e - s > 0.25 && ! (s <= 0.001 && e >= len - 0.001);
    }
    void setLoop (double s, double e)
    {
        const double len = lengthSec.load();
        if (e < s) std::swap (s, e);
        s = std::clamp (s, 0.0, len); e = std::clamp (e, 0.0, len);
        loopStartSec.store (s); loopEndSec.store (e);
    }
    void loopHalve()  { const double s = loopStartSec.load(), l = loopEndSec.load() - s; if (l > 0.5) setLoop (s, s + l * 0.5); }
    void loopDouble() { const double s = loopStartSec.load(), l = loopEndSec.load() - s; setLoop (s, std::min (lengthSec.load(), s + l * 2.0)); }
    // move the loop by its own length (dir = +1 forward, -1 back), keeping its size
    void loopStep (int dir)
    {
        const double s = loopStartSec.load(), e = loopEndSec.load(), l = e - s, len = lengthSec.load();
        if (l <= 0.0) return;
        const double ns = std::clamp (s + dir * l, 0.0, std::max (0.0, len - l));
        setLoop (ns, ns + l);
    }
    void loopReset() { loopOn.store (false); setLoop (0.0, lengthSec.load()); }

    // Analysis results (offline, whole file)
    std::atomic<float> lufs { -100.0f }, truePeak { -100.0f }, range { -1.0f };

    // Playback position in samples at `rate` (audio thread writes, GUI reads)
    std::atomic<juce::int64> playPos { 0 };

    // Waveform overviews (min/max per point): mid, left, right. Written before state becomes Ready.
    std::vector<float> thumbMin, thumbMax;
    std::vector<float> thumbLMin, thumbLMax, thumbRMin, thumbRMax;

    // Source file details (written before state becomes Ready)
    juce::String formatName;
    double sourceRate = 0.0;
    int bitDepth = 0, numChannels = 0;
    bool isFloat = false;
    juce::int64 fileBytes = 0;
};

using RefTrackPtr = std::shared_ptr<RefTrack>;
