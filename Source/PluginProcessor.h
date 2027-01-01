#pragma once
#include <JuceHeader.h>
#include <mutex>
#include "RefTrack.h"
#include "Dsp/Loudness.h"
#include "Dsp/ListenFilter.h"
#include "Dsp/Matching.h"
#include "Dsp/Monitor.h"
#include "Dsp/MusicalTime.h"
#include "Dsp/Align.h"
#include "ReportEngine.h"
#include "PhaseEngine.h"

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
    // automation / MIDI-map extras
    inline constexpr const char* matchSelectedTrig = "matchSelected";
    inline constexpr const char* matchAllTrig      = "matchAllNow";
    inline constexpr const char* cueSelect   = "cueSelect";
    inline constexpr const char* trackGain   = "trackGain";
    inline constexpr const char* pageSelect  = "pageSelect";
    inline constexpr const char* meterZoom   = "meterZoom";
    inline constexpr const char* compactMode = "compactMode";
    inline constexpr const char* uiSize      = "uiSize";
    inline constexpr const char* soloInPlace = "soloInPlace";
    inline constexpr const char* filterPreset= "filterPreset";
    inline constexpr const char* zoomLink    = "filterZoomLock";
}

// Pages in the order of the Select page parameter
inline const juce::StringArray& pageParamNames()
{
    static const juce::StringArray n { "Playback", "Spectrum", "Stereo", "Stereo Image", "Correlation", "Dynamics", "Loudness" };
    return n;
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
                         public juce::ChangeBroadcaster,
                         private juce::AudioProcessorValueTreeState::Listener,
                         private juce::AsyncUpdater,
                         private juce::Timer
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
    double getSyncStart();                  // the selected track's Sync start (Global or its own)
    void setSyncStart (double seconds);
    void setUseGlobalSync (bool global);
    double getHostTimeSec() const { return hostTimeSec.load(); }
    bool isHostPlaying() const { return hostPlaying.load(); }
    // counts audio blocks; the analyser treats a stream as stopped when this stops moving
    std::atomic<juce::uint32> blocksProcessed { 0 };
    double getSampleRateSafe() const { return currentRate.load(); }
    double getHostBpm() const { return hostBpm.load(); }
    int getTimeSigNum() const { return timeSigNum.load(); }
    int getTimeSigDen() const { return timeSigDen.load(); }

    // ---- loudness matching ----
    bool applyMatch();                      // uses matchMode/targetLufs; false if there was nothing to match against
    bool applyMatch (bool all);             // same, with the scope given (Match selected / Match all)

    // ---- per-track settings ----
    void syncParamsFromSelectedTrack();     // mirror the selected track's mode, gain and cue into their parameters
    void setTrackPlayMode (int index, PlayMode m);
    void applyPlayModeToAll();
    void clearTrackSettings (int index);
    void replaceTrackFile (int index, const juce::File& f, bool keepSettings);
    void relinkTrack (int index, const juce::File& f);
    int countMissing();
    std::atomic<int> missingGeneration { 0 };   // bumps when a session or set brings tracks that may be missing

    // ---- reference sets (presets of tracks) ----
    juce::ValueTree tracksToTree (const juce::File& relativeTo = {});
    void loadTracksFromTree (const juce::ValueTree& tracksTree, const juce::File& relativeTo = {});
    bool saveSet (const juce::File& f);
    bool loadSet (const juce::File& f);
    static juce::File setsFolder();
    static juce::File defaultSetFile() { return setsFolder().getChildFile ("Default.refdeckset"); }
    static juce::File appSettingsFile();
    void saveUserDefaults();          // current settings become the defaults for new instances
    void applyUserDefaults();
    static void clearUserDefaults();  // back to factory defaults
    static bool hasUserDefaults();
    static bool loadDefaultSetInNewInstances();
    static void setLoadDefaultSetInNewInstances (bool b);
    juce::String currentSetName;            // message thread
    juce::File currentSetFile;
    void archiveSet (const juce::File& destFolder, std::function<void (juce::String)> onDone);
    std::atomic<bool> archiving { false };
    juce::String archiveStatus;             // message thread

    std::atomic<bool> resetAnalysisOnTrackChange { false };
    std::atomic<float> outRmsL { 0.0f }, outRmsR { 0.0f };   // last block's RMS (linear)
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

    // ---- alignment window (delay compensation) ----
    enum class AlignListen { Normal = 0, Sum = 1, Difference = 2 };
    std::atomic<int> alignListen { 0 };       // what you hear while the window is open
    std::atomic<bool> alignActive { false };  // window open: measure the null and capture A and B
    std::atomic<float> nullDepthDb { 0.0f };  // level of A - B relative to A (lower = better aligned)
    std::atomic<bool> nullValid { false };
    int getNudgeSamples() const;
    void setNudgeSamples (int samples);
    refdeck::AlignResult findAlignment();     // message thread; applies nothing
    void setAlignActive (bool on);

    // ---- graphics latency: delay the audio so it lines up with the graphs (reported to the host) ----
    std::atomic<float> graphicsLatencyMs { 0.0f };
    void setGraphicsLatencyMs (float ms);
    std::atomic<bool> refRunning { false };

    // settings (persisted)
    std::atomic<int> matchMode { (int) refdeck::MatchMode::BToA };
    std::atomic<float> targetLufs { -14.0f };
    std::atomic<double> syncStartSec { 0.0 };
    std::atomic<float> nudgeMs { 0.0f };

    // ---- reference storage: stream from disk (default) or keep in RAM ----
    std::atomic<bool> streamFromDisk { true };
    void setStreamFromDisk (bool b);                    // app-wide preference; reloads the tracks that follow it
    void setTrackStorage (int index, int storage);      // 0 = follow the setting, 1 = RAM, 2 = disk
    struct MemoryUse { juce::int64 ramBytes = 0, streamedBytes = 0; int streamed = 0, inRam = 0; };
    MemoryUse getMemoryUse();
    static bool loadStreamPreference();
    std::atomic<bool> revertToAOnClose { false };
    juce::ValueTree uiState { "UI" };       // message-thread only

    // ---- mix report: the mix is profiled while the host plays; references are profiled in the background ----
    ReportEngine reportEngine;
    PhaseEngine phaseEngine;     // track-against-track phasing from RefDeck Send instances
    refdeck::SourceStore sourceStore; // Spectrum page Sources overlay: per-send spectra
    refdeck::LaneStore laneStore;  // Lanes page: whole-song loudness timelines of the main output and each send
    juce::StringArray laneSources; // Lanes page: what each lane shows (message thread; saved with the set)
    void clearLanes();
    // Lanes page, references: frames computed from each loaded reference file in the background ("Ref: <name>")
    static juce::String refLaneName (const RefTrack& t) { return "Ref: " + t.name; }
    void requestReferenceLanes();
    RefTrackPtr findTrackForLane (const juce::String& laneName);
    double refLaneOffset (const RefTrack& t);   // reference seconds = song seconds + this (as Sync mode plays it)
    TrackAudioPtr getTrackAudio (const RefTrackPtr& t) { std::lock_guard<std::mutex> lk (trackLock); return t != nullptr ? t->audio : nullptr; }


private:
    void parameterChanged (const juce::String& id, float value) override;
    void handleAsyncUpdate() override;
    void timerCallback() override;
    std::atomic<bool> pendingMatchSel { false }, pendingMatchAll { false }, pendingCue { false }, pendingGain { false },
                      pendingTrackChange { false }, pendingMode { false }, pendingPreset { false };
    bool syncingParams = false, stateWasSet = false;
    float lastMatchSelParam = 0.0f, lastMatchAllParam = 0.0f;
    std::unique_ptr<juce::Thread> archiveThread;
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    RefTrackPtr makeTrack (const juce::File& f);
    void startLoad (RefTrackPtr t);
    void loadTrack (RefTrackPtr t, double rate, int generation);
    void renderReference (RefTrack* t, float* L, float* R, int n, PlayMode mode, bool playing,
                          juce::int64 hostSamples, bool hostTimeValid);

    juce::AudioFormatManager formats;
    juce::ThreadPool loader { 2 };

    // Keeps the part of a streamed reference that's about to play in memory, so the audio thread never waits on the disk
    struct Prefetcher : juce::Thread
    {
        explicit Prefetcher (RefDeckProcessor& p) : juce::Thread ("RefDeck prefetch"), proc (p) {}
        void run() override { while (! threadShouldExit()) { proc.prefetchStreamedAudio(); wait (25); } }
        RefDeckProcessor& proc;
    };
    Prefetcher prefetcher { *this };
    void prefetchStreamedAudio();
    bool shouldStream (const RefTrack& t) const;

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

    // alignment capture (audio thread writes while capturing; findAlignment pauses it to read)
    std::vector<float> capA, capB;
    std::atomic<int> capWrite { 0 }, capFilled { 0 };
    std::atomic<bool> capPaused { false };
    double nullDiffE = 0.0, nullRefE = 0.0;
    float lastNullNudge = 0.0f;

    // Lanes: the main output reduced to 100 ms frames on the audio thread, handed to the phase engine's thread
    refdeck::LaneFrameBuilder mainLaneBuilder;
    juce::AbstractFifo mainLaneFifo { 1024 };
    std::array<std::pair<juce::int64, refdeck::LaneFrame>, 1024> mainLaneBuf;
    void drainMainLanes (refdeck::LaneStore& store);
    std::map<juce::String, juce::int64> refLaneDone;   // lane name -> length it was computed for (message thread)
    juce::String lanesId;                 // names the file the lanes are kept in between sessions
    uint64_t lanesSavedGen = 0;
    juce::File lanesFile() const;
    void saveLanes();
public:
    // Reset analysis: clears the recorded lanes and keeps them in a new file from now on, so a copy of this Live set
    // (Save As) no longer shares one lanes history with the set it came from
    void startNewLanesHistory();
private:
    void loadLanes();

    // graphics-latency delay line
    juce::AudioBuffer<float> delayBuf;
    int delayWrite = 0;
    std::atomic<int> delaySamples { 0 };
    int lastDelaySamples = 0;
    void updateLatency();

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
    std::atomic<float>* pSoloInPlace = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RefDeckProcessor)
};
