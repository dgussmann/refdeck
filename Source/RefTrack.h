#pragma once
#include <JuceHeader.h>
#include <atomic>
#include <memory>

// One reference track held in RAM at the host sample rate.
struct RefTrack
{
    enum State { Loading = 0, Ready = 1, Failed = 2 };

    juce::File file;
    juce::String name;
    int id = 0;

    // Written by the loader while holding the processor's track lock; read by the audio thread under that lock.
    std::unique_ptr<juce::AudioBuffer<float>> audio;
    double rate = 0.0;

    std::atomic<int> state { Loading };
    std::atomic<double> lengthSec { 0.0 };

    // Per-track user settings (kept when you switch tracks)
    std::atomic<double> cueSec { 0.0 };
    std::atomic<double> loopStartSec { 0.0 }, loopEndSec { 0.0 };
    std::atomic<bool> loopOn { false };
    std::atomic<float> matchGainDb { 0.0f };

    // Analysis results (offline, whole file)
    std::atomic<float> lufs { -100.0f }, truePeak { -100.0f };

    // Playback position in samples at `rate` (audio thread writes, GUI reads)
    std::atomic<juce::int64> playPos { 0 };

    // Waveform overview: min/max of the mid signal, written before state becomes Ready
    std::vector<float> thumbMin, thumbMax;
};

using RefTrackPtr = std::shared_ptr<RefTrack>;
