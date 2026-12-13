#pragma once
#include <JuceHeader.h>
#include <mutex>
#include "RefTrack.h"
#include "Dsp/Loudness.h"
#include "Dsp/ListenFilter.h"
#include "Dsp/Matching.h"
#include "Dsp/Monitor.h"
#include "Dsp/MusicalTime.h"

namespace ParamIDs
{
    inline constexpr const char* monitorB   = "monitorB";
    inline constexpr const char* refSelect  = "refSelect";
    inline constexpr const char* levelA     = "levelA";
    inline constexpr const char* levelB     = "levelB";
    inline constexpr const char* playMode   = "playMode";
    inline constexpr const char* manualPlay = "manualPlay";
    inline constexpr const char* filterOn   = "filterOn";
    inline constexpr const char* filterFreq = "filterFreq";
    inline constexpr const char* filterWidth= "filterWidth";
    inline constexpr const char* filterSlope= "filterSlope";
    inline constexpr const char* filterType = "filterType";
    inline constexpr const char* monitorMode= "monitorMode";
    inline constexpr const char* swapLR     = "swapLR";
    inline constexpr const char* matchAll   = "matchAll";
}

enum class PlayMode { Sync = 0, Latch, Cue, Manual };

// Single-writer / single-reader stereo FIFO from the audio thread to the analyser.
class StereoFifo
{
public:
    explicit StereoFifo (int size = 1 << 16) : fifo (size) { buf.setSize (2, size); }
    void push (const float* L, const float* R, int n)
    {
        int s1, n1, s2, n2;
        fifo.prepareToWrite (n, s1, n1, s2, n2);
        if (n1 > 0) { buf.copyFrom (0, s1, L, n1); buf.copyFrom (1, s1, R, n1); }
        if (n2 > 0) { buf.copyFrom (0, s2, L + n1, n2); buf.copyFrom (1, s2, R + n1, n2); }
        fifo.finishedWrite (n1 + n2);
    }
    int pull (float* L, float* R, int maxN)
    {
        int s1, n1, s2, n2;
        fifo.prepareToRead (maxN, s1, n1, s2, n2);
        if (n1 > 0) { juce::FloatVectorOperations::copy (L, buf.getReadPointer (0, s1), n1); juce::FloatVectorOperations::copy (R, buf.getReadPointer (1, s1), n1); }
        if (n2 > 0) { juce::FloatVectorOperations::copy (L + n1, buf.getReadPointer (0, s2), n2); juce::FloatVectorOperations::copy (R + n1, buf.getReadPointer (1, s2), n2); }
        fifo.finishedRead (n1 + n2);
        return n1 + n2;
    }
private:
    juce::AbstractFifo fifo;
    juce::AudioBuffer<float> buf;
};

class RefDeckProcessor : public juce::AudioProcessor,
                         public juce::ChangeBroadcaster
{
public:
    RefDeckProcessor();
    ~RefDeckProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "RefDeck"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    // ---- tracks (message thread) ----
    void addFiles (const juce::Array<juce::File>& files);
    void addFolder (const juce::File& folder);
    void removeTrack (int index);
    void removeAllTracks();
    void moveTrack (int from, int to);
    void sortTracks (bool byLoudness);
    std::vector<RefTrackPtr> getTracksSnapshot();
    int getNumTracks();
    RefTrackPtr getTrack (int index);
    int getSelectedIndex() const;
    void selectTrack (int index);           // also notifies the host
    void setMonitorB (bool b);
    bool isMonitoringB() const;
    juce::AudioFormatManager& getFormats() { return formats; }

    // ---- transport helpers ----
    void requestSeek (double seconds);      // jump the current reference (Latch/Cue/Manual)
    void setSyncStartHere();                // Sync: reference cue lines up with the current DAW position
    double getHostTimeSec() const { return hostTimeSec.load(); }
    bool isHostPlaying() const { return hostPlaying.load(); }
    double getSampleRateSafe() const { return currentRate.load(); }
    double getHostBpm() const { return hostBpm.load(); }
    int getTimeSigNum() const { return timeSigNum.load(); }
    int getTimeSigDen() const { return timeSigDen.load(); }

    // ---- loudness matching ----
    bool applyMatch();                      // uses matchMode/targetLufs; false if there was nothing to match against
    void clearMatch();
    float getMatchGainA() const { return matchGainA.load(); }
    float getStoredMatchGainA() const { return matchGainA.load(); }
    float getTrackMatch (const RefTrack& t) const { return t.matchGainDb.load(); }
    bool isMatchAll() const { return pMatchAll->load() > 0.5f; }

    // ---- editor lifecycle ----
    void editorClosing();

    juce::AudioProcessorValueTreeState apvts;
    refdeck::LoudnessMeter meterA, meterB;  // pre-match; add match gain for display
    refdeck::LoudnessMeter meterAF, meterBF; // post-match, through the listening filter (Dynamics page post-filter)
    std::atomic<bool> postFilterMeters { false };
    int getFilterSlopeDb() const { return ((int) pFilterSlope->load() + 1) * 12; }
    StereoFifo fifoA, fifoB;                // post-match signals for the analyser
    std::atomic<float> outPeakL { 0.0f }, outPeakR { 0.0f };
    std::atomic<bool> refRunning { false };

    // settings (persisted)
    std::atomic<int> matchMode { (int) refdeck::MatchMode::BToA };
    std::atomic<float> targetLufs { -14.0f };
    std::atomic<double> syncStartSec { 0.0 };
    std::atomic<float> nudgeMs { 0.0f };
    std::atomic<bool> revertToAOnClose { false };
    juce::ValueTree uiState { "UI" };       // message-thread only


private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    RefTrackPtr makeTrack (const juce::File& f);
    void startLoad (RefTrackPtr t);
    void loadTrack (RefTrackPtr t, double rate);
    void renderReference (RefTrack* t, float* L, float* R, int n, PlayMode mode, bool playing,
                          juce::int64 hostSamples, bool hostTimeValid);

    juce::AudioFormatManager formats;
    juce::ThreadPool loader { 2 };

    std::mutex trackLock;
    std::vector<RefTrackPtr> tracks;
    int nextTrackId = 1;

    std::atomic<float> matchGainA { 0.0f };
    std::atomic<double> currentRate { 0.0 };
    std::atomic<double> hostTimeSec { 0.0 };
    std::atomic<bool> hostPlaying { false };
    std::atomic<double> hostBpm { 120.0 };
    std::atomic<int> timeSigNum { 4 }, timeSigDen { 4 };
    std::atomic<juce::int64> seekRequest { -1 };

    // audio-thread state
    refdeck::ListenFilter filter, filterA2, filterB2;
    juce::AudioBuffer<float> pfBuf;
    refdeck::MonitorMatrix monitor;
    juce::AudioBuffer<float> refBuf, aBuf;
    juce::SmoothedValue<float> gainA, gainB, bMix;
    int activeTrack = -1;      // index currently audible on B
    int activeTrackId = -1;
    float refFade = 1.0f;
    bool wasPlaying = false, wasMonitoringB = false, wasManual = false;

    std::atomic<float>* pMonitorB = nullptr; std::atomic<float>* pRefSelect = nullptr;
    std::atomic<float>* pLevelA = nullptr;   std::atomic<float>* pLevelB = nullptr;
    std::atomic<float>* pPlayMode = nullptr; std::atomic<float>* pManual = nullptr;
    std::atomic<float>* pFilterOn = nullptr; std::atomic<float>* pFilterFreq = nullptr;
    std::atomic<float>* pFilterWidth = nullptr; std::atomic<float>* pFilterSlope = nullptr;
    std::atomic<float>* pFilterType = nullptr;  std::atomic<float>* pMonitorMode = nullptr;
    std::atomic<float>* pSwapLR = nullptr;     std::atomic<float>* pMatchAll = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RefDeckProcessor)
};
