#include "PluginProcessor.h"
#include "PluginEditor.h"

using namespace refdeck;

namespace
{
    constexpr int kFadeLen = 256;      // track-switch crossfade (samples)
    constexpr int kLoopXfade = 256;    // loop wrap crossfade (samples)
    constexpr double kMaxSeconds = 30.0 * 60.0;          // in RAM
    constexpr double kMaxStreamSeconds = 4.0 * 3600.0;   // streamed from disk
    constexpr int kThumbPoints = 4000;
}

RefDeckProcessor::RefDeckProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMS", createLayout())
{
    formats.registerBasicFormats();

    pMonitorB   = apvts.getRawParameterValue (ParamIDs::monitorB);
    pRefSelect  = apvts.getRawParameterValue (ParamIDs::refSelect);
    pLevelA     = apvts.getRawParameterValue (ParamIDs::levelA);
    pLevelB     = apvts.getRawParameterValue (ParamIDs::levelB);
    pPlayMode   = apvts.getRawParameterValue (ParamIDs::playMode);
    pManual     = apvts.getRawParameterValue (ParamIDs::manualPlay);
    pFilterOn   = apvts.getRawParameterValue (ParamIDs::filterOn);
    pFilterFreq = apvts.getRawParameterValue (ParamIDs::filterFreq);
    pFilterWidth= apvts.getRawParameterValue (ParamIDs::filterWidth);
    pFilterSlope= apvts.getRawParameterValue (ParamIDs::filterSlope);
    pFilterType = apvts.getRawParameterValue (ParamIDs::filterType);
    pMonitorMode= apvts.getRawParameterValue (ParamIDs::monitorMode);
    pSwapLR     = apvts.getRawParameterValue (ParamIDs::swapLR);
    pMatchAll   = apvts.getRawParameterValue (ParamIDs::matchAll);
    pSoloInPlace= apvts.getRawParameterValue (ParamIDs::soloInPlace);
    for (auto id : { ParamIDs::playMode, ParamIDs::refSelect, ParamIDs::matchSelectedTrig, ParamIDs::matchAllTrig,
                     ParamIDs::cueSelect, ParamIDs::trackGain, ParamIDs::filterPreset })
        apvts.addParameterListener (id, this);
    streamFromDisk.store (loadStreamPreference());
    {   // clear disk-cache files left behind by a crash (normal ones are removed as soon as they're opened)
        for (auto& f : TrackAudio::cacheFolder().findChildFiles (juce::File::findFiles, false, "*.f32"))
            if (f.getLastModificationTime() < juce::Time::getCurrentTime() - juce::RelativeTime::hours (6)) f.deleteFile();
    }
    prefetcher.startThread (juce::Thread::Priority::normal);
    reportEngine.getTracks = [this] { return getTracksSnapshot(); };
    reportEngine.getAudio = [this] (const RefTrackPtr& t) { return getTrackAudio (t); };
    reportEngine.getSampleRate = [this] { return currentRate.load(); };
    reportEngine.startThread (juce::Thread::Priority::low);
    phaseEngine.getSampleRate = [this] { return currentRate.load(); };
    phaseEngine.getBpm = [this] { return getHostBpm(); };
    phaseEngine.getTimeSigNum = [this] { return getTimeSigNum(); };
    phaseEngine.getTimeSigDen = [this] { return getTimeSigDen(); };
    phaseEngine.lanes = &laneStore;
    phaseEngine.sources = &sourceStore;
    phaseEngine.drainMainLanes = [this] (refdeck::LaneStore& st) { drainMainLanes (st); };
    phaseEngine.startThread (juce::Thread::Priority::low);
    applyUserDefaults();  // your saved defaults; a recalled session overrides them in setStateInformation
    startTimer (700); // a new instance with no session state may load the default reference set

    meterA.prepare (48000.0);
    meterB.prepare (48000.0);
    meterAF.prepare (48000.0, 600.0);
    meterBF.prepare (48000.0, 600.0);
}

RefDeckProcessor::~RefDeckProcessor()
{
    phaseEngine.stopThread (3000);
    reportEngine.stopThread (4000);
    stopTimer();
    cancelPendingUpdate();
    for (auto id : { ParamIDs::playMode, ParamIDs::refSelect, ParamIDs::matchSelectedTrig, ParamIDs::matchAllTrig,
                     ParamIDs::cueSelect, ParamIDs::trackGain, ParamIDs::filterPreset })
        apvts.removeParameterListener (id, this);
    if (archiveThread != nullptr) archiveThread->stopThread (10000);
    for (auto& t : getTracksSnapshot()) t->cancelLoad.store (true);
    prefetcher.stopThread (2000);
    loader.removeAllJobs (true, 20000);
}

juce::AudioProcessorValueTreeState::ParameterLayout RefDeckProcessor::createLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout l;
    l.add (std::make_unique<AudioParameterBool> (ParameterID { ParamIDs::monitorB, 1 }, "A/B (B = reference)", false));
    l.add (std::make_unique<AudioParameterInt>  (ParameterID { ParamIDs::refSelect, 1 }, "Reference track", 1, 64, 1));
    l.add (std::make_unique<AudioParameterFloat> (ParameterID { ParamIDs::levelA, 1 }, "A level",
                                                  NormalisableRange<float> (-24.0f, 12.0f, 0.1f), 0.0f, AudioParameterFloatAttributes().withLabel ("dB")));
    l.add (std::make_unique<AudioParameterFloat> (ParameterID { ParamIDs::levelB, 1 }, "B level",
                                                  NormalisableRange<float> (-24.0f, 12.0f, 0.1f), 0.0f, AudioParameterFloatAttributes().withLabel ("dB")));
    l.add (std::make_unique<AudioParameterChoice> (ParameterID { ParamIDs::playMode, 1 }, "Playback mode",
                                                   StringArray { "Sync", "Latch", "Cue", "Manual" }, 0));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { ParamIDs::manualPlay, 1 }, "Manual play", false));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { ParamIDs::filterOn, 1 }, "Listen filter", false));
    NormalisableRange<float> fr (20.0f, 20000.0f);
    fr.setSkewForCentre (640.0f);
    l.add (std::make_unique<AudioParameterFloat> (ParameterID { ParamIDs::filterFreq, 1 }, "Filter centre", fr, 1000.0f,
                                                  AudioParameterFloatAttributes().withLabel ("Hz")));
    l.add (std::make_unique<AudioParameterFloat> (ParameterID { ParamIDs::filterWidth, 1 }, "Filter width",
                                                  NormalisableRange<float> (1.0f, 10.0f, 0.01f), 2.0f, AudioParameterFloatAttributes().withLabel ("oct")));
    l.add (std::make_unique<AudioParameterChoice> (ParameterID { ParamIDs::filterSlope, 1 }, "Filter slope",
                                                   StringArray { "12 dB/oct", "24 dB/oct", "36 dB/oct", "48 dB/oct" }, 3));
    l.add (std::make_unique<AudioParameterChoice> (ParameterID { ParamIDs::filterType, 1 }, "Filter type",
                                                   StringArray { "Band", "Low-pass", "High-pass" }, 0));
    l.add (std::make_unique<AudioParameterChoice> (ParameterID { ParamIDs::monitorMode, 1 }, "Monitor",
                                                   StringArray { "Stereo", "Mono", "Left", "Right", "Sides" }, 0));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { ParamIDs::swapLR, 1 }, "Swap L/R", false));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { ParamIDs::matchAll, 1 }, "Match all references", true));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { ParamIDs::matchSelectedTrig, 1 }, "Loudness match (selected track)", false));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { ParamIDs::matchAllTrig, 1 }, "Loudness match all", false));
    l.add (std::make_unique<AudioParameterInt>  (ParameterID { ParamIDs::cueSelect, 1 }, "Select cue (selected track)", 1, 4, 1));
    l.add (std::make_unique<AudioParameterFloat> (ParameterID { ParamIDs::trackGain, 1 }, "Track gain (selected track)",
                                                  NormalisableRange<float> (-24.0f, 24.0f, 0.1f), 0.0f, AudioParameterFloatAttributes().withLabel ("dB")));
    l.add (std::make_unique<AudioParameterChoice> (ParameterID { ParamIDs::pageSelect, 1 }, "Select page", pageParamNames(), 1));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { ParamIDs::meterZoom, 1 }, "Meter zoom", false));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { ParamIDs::compactMode, 1 }, "Compact view", false));
    l.add (std::make_unique<AudioParameterChoice> (ParameterID { ParamIDs::uiSize, 1 }, "Window size", StringArray { "S", "M", "L", "XL" }, 1));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { ParamIDs::soloInPlace, 1 }, "Solo in place (L / R)", false));
    l.add (std::make_unique<AudioParameterChoice> (ParameterID { ParamIDs::filterPreset, 1 }, "Filter preset",
                                                   StringArray { "None", "Sub", "Bass", "Low Mid", "Mid", "High", "Spot" }, 0));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { ParamIDs::zoomLink, 1 }, "Filter zoom lock", false));
    return l;
}

bool RefDeckProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::stereo() && out != juce::AudioChannelSet::mono()) return false;
    return layouts.getMainInputChannelSet() == out;
}

void RefDeckProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    const bool rateChanged = std::abs (currentRate.load() - sampleRate) > 0.5;
    currentRate.store (sampleRate);

    refBuf.setSize (2, samplesPerBlock * 2 + 32, false, false, true);
    aBuf.setSize (4, samplesPerBlock * 2 + 32, false, false, true); // 0-1 = A copy, 2-3 = old-track crossfade

    meterA.prepare (sampleRate);
    meterB.prepare (sampleRate);
    meterAF.prepare (sampleRate, 600.0);
    meterBF.prepare (sampleRate, 600.0);
    filter.prepare (sampleRate);
    filterA2.prepare (sampleRate);
    filterB2.prepare (sampleRate);
    pfBuf.setSize (2, samplesPerBlock * 2 + 32, false, false, true);
    {
        int capSize = 1; while (capSize < (int) (sampleRate * 3.0)) capSize <<= 1;
        capA.assign ((size_t) capSize, 0.0f); capB.assign ((size_t) capSize, 0.0f);
        capWrite.store (0); capFilled.store (0);
        delayBuf.setSize (2, (int) (sampleRate * 0.25) + samplesPerBlock + 8);
        delayBuf.clear(); delayWrite = 0;
        updateLatency();
    }
    mainLaneBuilder.prepare (sampleRate);
    monitor.prepare (sampleRate);
    for (auto* s : { &gainA, &gainB, &bMix }) s->reset (sampleRate, 0.015);
    gainA.setCurrentAndTargetValue (1.0f);
    gainB.setCurrentAndTargetValue (1.0f);
    bMix.setCurrentAndTargetValue (pMonitorB->load() > 0.5f ? 1.0f : 0.0f);

    if (rateChanged)
        for (auto& t : getTracksSnapshot())
            startLoad (t);
}

// ---------------------------------------------------------------------------------------------------------------
void RefDeckProcessor::renderReference (RefTrack* t, float* L, float* R, int n, PlayMode mode, bool playing,
                                        juce::int64 hostSamples, bool hostTimeValid)
{
    const auto& a = *t->audio;
    const double sr = t->rate;
    const juce::int64 len = a.length;
    const float* srcL = a.l;
    const float* srcR = a.r;

    juce::int64 ls = (juce::int64) (t->loopStartSec.load() * sr);
    juce::int64 le = (juce::int64) (t->loopEndSec.load() * sr);
    ls = juce::jlimit<juce::int64> (0, len, ls);
    le = juce::jlimit<juce::int64> (0, len, le);
    const bool loop = t->loopOn.load() && le - ls > 2048;

    juce::int64 pos;
    if (mode == PlayMode::Sync)
    {
        if (! hostTimeValid) return;
        const double start = t->useGlobalSync.load() ? syncStartSec.load() : t->syncStartSec.load();
        pos = hostSamples - (juce::int64) std::llround ((start - t->cueSec.load()) * sr)
              + (juce::int64) std::llround (nudgeMs.load() * 0.001 * sr);
    }
    else
        pos = t->playPos.load();

    auto wrap = [&] (juce::int64 p) { return (loop && p >= le) ? ls + (p - ls) % (le - ls) : p; };

    if (! playing)
    {
        if (mode == PlayMode::Sync) t->playPos.store (wrap (pos));
        return;
    }

    for (int i = 0; i < n; ++i)
    {
        pos = wrap (pos);
        if (pos >= 0 && pos < len)
        {
            float l = srcL[pos], r = srcR[pos];
            if (loop && pos >= le - kLoopXfade && ls >= kLoopXfade)
            {
                const float x = (float) (pos - (le - kLoopXfade)) / (float) kLoopXfade;
                const juce::int64 q = ls - kLoopXfade + (pos - (le - kLoopXfade));
                l = l * (1.0f - x) + srcL[q] * x;
                r = r * (1.0f - x) + srcR[q] * x;
            }
            L[i] = l; R[i] = r;
        }
        ++pos;
    }
    t->playPos.store (wrap (pos));
}

void RefDeckProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    blocksProcessed.fetch_add (1, std::memory_order_relaxed);
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();
    if (n <= 0) return;
    if (refBuf.getNumSamples() < n) return; // host broke its promise; stay silent rather than allocate
    const double sr = getSampleRate() > 0 ? getSampleRate() : currentRate.load();

    float* L = buffer.getWritePointer (0);
    float* R = buffer.getNumChannels() > 1 ? buffer.getWritePointer (1) : L;

    // ---- host transport ----
    bool playing = false, timeValid = false;
    juce::int64 hostSamples = 0;
    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
        {
            playing = pos->getIsPlaying();
            if (auto bpm = pos->getBpm()) if (*bpm > 1.0) hostBpm.store (*bpm);
            if (auto ts = pos->getTimeSignature()) if (ts->numerator > 0 && ts->denominator > 0) { timeSigNum.store (ts->numerator); timeSigDen.store (ts->denominator); }
            if (auto ts = pos->getTimeInSamples()) { hostSamples = *ts; timeValid = true; }
            else if (auto tsec = pos->getTimeInSeconds()) { hostSamples = (juce::int64) std::llround (*tsec * sr); timeValid = true; }
        }
    hostPlaying.store (playing);
    hostTimeSec.store ((double) hostSamples / sr);

    const auto mode = (PlayMode) juce::jlimit (0, 3, (int) pPlayMode->load());
    const bool manual = pManual->load() > 0.5f;
    const bool monB = pMonitorB->load() > 0.5f;
    const bool running = mode == PlayMode::Manual ? manual : playing;

    // ---- A (your mix) ----
    float* aL = aBuf.getWritePointer (0);
    float* aR = aBuf.getWritePointer (1);
    juce::FloatVectorOperations::copy (aL, L, n);
    juce::FloatVectorOperations::copy (aR, R, n);
    // mix report: the mix as it arrives (before match gain), while the song plays
    if (playing && reportEngine.captureEnabled.load (std::memory_order_relaxed))
        reportEngine.capture.push (aL, aR, n, timeValid ? (double) hostSamples / sr : -1.0);
    // Lanes page: the main output, frame by frame, while the song plays
    if (playing && timeValid)
        mainLaneBuilder.push (aL, aR, n, hostSamples, [this] (juce::int64 idx, const refdeck::LaneFrame& f)
        {
            int s1, n1, s2, n2;
            mainLaneFifo.prepareToWrite (1, s1, n1, s2, n2);
            if (n1 > 0) { mainLaneBuf[(size_t) s1] = { idx, f }; mainLaneFifo.finishedWrite (1); }
        });

    // ---- B (reference) ----
    refBuf.clear (0, n);
    float* bL = refBuf.getWritePointer (0);
    float* bR = refBuf.getWritePointer (1);
    float trackMatchDb = 0.0f;
    bool bAudible = false;

    {
        std::unique_lock<std::mutex> lk (trackLock, std::try_to_lock);
        if (lk.owns_lock())
        {
            const int want = (int) pRefSelect->load() - 1;
            RefTrack* t = (want >= 0 && want < (int) tracks.size()) ? tracks[(size_t) want].get() : nullptr;
            auto usable = [sr] (RefTrack* x) { return x && x->state.load() == RefTrack::Ready && x->audio && std::abs (x->rate - sr) < 0.5; };

            RefTrack* old = nullptr;
            const int wantId = t ? t->id : -1;
            const bool switched = wantId != activeTrackId;
            if (switched)
            {
                for (auto& x : tracks) if (x->id == activeTrackId) old = x.get();
                activeTrackId = wantId;
                meterB.reset();
            }

            const bool cueTrigger = switched || (monB && ! wasMonitoringB) || (running && ! (mode == PlayMode::Manual ? wasManual : wasPlaying));
            if (t && mode == PlayMode::Cue && cueTrigger)
                t->playPos.store ((juce::int64) (t->cueSec.load() * (t->rate > 0 ? t->rate : sr)));

            const auto seek = seekRequest.exchange (-1);
            if (t && seek >= 0 && mode != PlayMode::Sync) t->playPos.store (seek);

            if (usable (t))
            {
                renderReference (t, bL, bR, n, mode, running, hostSamples, timeValid);
                trackMatchDb = getTrackMatch (*t);
                bAudible = running;
            }

            if (switched && old != nullptr && usable (old) && running)
            {
                float* xL = aBuf.getWritePointer (2);
                float* xR = aBuf.getWritePointer (3);
                juce::FloatVectorOperations::clear (xL, n);
                juce::FloatVectorOperations::clear (xR, n);
                renderReference (old, xL, xR, n, mode, running, hostSamples, timeValid);
                const float oldGain = (float) dbToGain (getTrackMatch (*old));
                const float newGain = (float) dbToGain (trackMatchDb);
                const int f = std::min (n, kFadeLen);
                for (int i = 0; i < n; ++i)
                {
                    const float x = i < f ? (float) i / (float) f : 1.0f;
                    // old track is mixed in at its own match gain relative to the new one
                    const float og = (1.0f - x) * (newGain > 0 ? oldGain / newGain : 1.0f);
                    bL[i] = bL[i] * x + xL[i] * og;
                    bR[i] = bR[i] * x + xR[i] * og;
                }
            }
            else if (switched && running)
            {
                const int f = std::min (n, kFadeLen);
                for (int i = 0; i < f; ++i) { const float x = (float) i / (float) f; bL[i] *= x; bR[i] *= x; }
            }
        }
    }
    refRunning.store (bAudible);
    wasPlaying = playing; wasMonitoringB = monB; wasManual = manual;

    // ---- metering (pre-match) ----
    meterA.process (aL, aR, n, playing || mode == PlayMode::Manual);
    if (bAudible) meterB.process (bL, bR, n, true);

    // ---- analyser feed (post-match) ----
    {
        const float ga = (float) dbToGain (getMatchGainA()), gb = (float) dbToGain (trackMatchDb);
        float* tL = aBuf.getWritePointer (2);
        float* tR = aBuf.getWritePointer (3);
        juce::FloatVectorOperations::multiply (tL, aL, ga, n);
        juce::FloatVectorOperations::multiply (tR, aR, ga, n);
        fifoA.push (tL, tR, n);
        const bool post = postFilterMeters.load();
        const auto ftype = (FilterType) juce::jlimit (0, 2, (int) pFilterType->load());
        if (post)
        {
            // dynamics of just the listening filter's band (Dynamics page, Post-filter)
            float* pL = pfBuf.getWritePointer (0); float* pR = pfBuf.getWritePointer (1);
            juce::FloatVectorOperations::copy (pL, tL, n); juce::FloatVectorOperations::copy (pR, tR, n);
            filterA2.snapOn();
            filterA2.process (pL, pR, n, pFilterFreq->load(), pFilterWidth->load(), getFilterSlopeDb(), true, ftype);
            meterAF.process (pL, pR, n, playing || mode == PlayMode::Manual);
        }
        if (bAudible)
        {
            juce::FloatVectorOperations::multiply (tL, bL, gb, n);
            juce::FloatVectorOperations::multiply (tR, bR, gb, n);
            fifoB.push (tL, tR, n);
            if (post)
            {
                float* pL = pfBuf.getWritePointer (0); float* pR = pfBuf.getWritePointer (1);
                juce::FloatVectorOperations::copy (pL, tL, n); juce::FloatVectorOperations::copy (pR, tR, n);
                filterB2.snapOn();
                filterB2.process (pL, pR, n, pFilterFreq->load(), pFilterWidth->load(), getFilterSlopeDb(), true, ftype);
                meterBF.process (pL, pR, n, true);
            }
        }
    }

    // ---- output: A/B crossfade with match + fader gains ----
    gainA.setTargetValue ((float) dbToGain (pLevelA->load() + getMatchGainA()));
    gainB.setTargetValue ((float) dbToGain (pLevelB->load() + trackMatchDb));
    bMix.setTargetValue (monB ? 1.0f : 0.0f);
    const bool aligning = alignActive.load();
    if (aligning && bAudible && running)
    {
        // null depth (A - B at the matched levels) and a capture of both for "Find offset"
        const float ga = (float) dbToGain (getMatchGainA()), gb = (float) dbToGain (trackMatchDb);
        double d = 0, r = 0;
        for (int i = 0; i < n; ++i)
        {
            const float xl = aL[i] * ga - bL[i] * gb, xr = aR[i] * ga - bR[i] * gb;
            d += (double) xl * xl + (double) xr * xr;
            r += (double) aL[i] * aL[i] * ga * ga + (double) aR[i] * aR[i] * ga * ga;
        }
        // start fresh whenever the offset changes, so the reading answers each step straight away
        const float nudgeNow = nudgeMs.load();
        if (nudgeNow != lastNullNudge) { nullDiffE = 0; nullRefE = 0; lastNullNudge = nudgeNow; }
        const double k = std::exp (-(double) n / (0.3 * sr));
        nullDiffE = nullDiffE * k + d; nullRefE = nullRefE * k + r;
        if (nullRefE > 1e-9) { nullDepthDb.store ((float) (10.0 * std::log10 (std::max (nullDiffE, 1e-12) / nullRefE))); nullValid.store (true); }
        if (! capPaused.load() && ! capA.empty())
        {
            const int mask = (int) capA.size() - 1;
            int w = capWrite.load();
            for (int i = 0; i < n; ++i) { capA[(size_t) w] = aL[i] + aR[i]; capB[(size_t) w] = bL[i] + bR[i]; w = (w + 1) & mask; }
            capWrite.store (w);
            capFilled.store (std::min ((int) capA.size(), capFilled.load() + n));
        }
    }
    const int listen = aligning ? alignListen.load() : 0;
    if (listen != 0)
    {
        for (int i = 0; i < n; ++i)
        {
            bMix.getNextValue();
            const float ga = gainA.getNextValue(), gb = gainB.getNextValue() * (listen == 2 ? -1.0f : 1.0f);
            const float s = listen == 1 ? 0.5f : 1.0f;
            L[i] = (aL[i] * ga + bL[i] * gb) * s;
            if (R != L) R[i] = (aR[i] * ga + bR[i] * gb) * s;
        }
    }
    else
    for (int i = 0; i < n; ++i)
    {
        const float m = bMix.getNextValue();
        const float ga = gainA.getNextValue() * (1.0f - m), gb = gainB.getNextValue() * m;
        L[i] = aL[i] * ga + bL[i] * gb;
        if (R != L) R[i] = aR[i] * ga + bR[i] * gb;
    }

    // ---- monitor mode (mono / L / R / sides / swap) and listening filter ----
    if (R != L)
    {
        monitor.process (L, R, n, (MonitorMode) juce::jlimit (0, 4, (int) pMonitorMode->load()), pSwapLR->load() > 0.5f, pSoloInPlace->load() > 0.5f);
        filter.process (L, R, n, pFilterFreq->load(), pFilterWidth->load(), getFilterSlopeDb(),
                        pFilterOn->load() > 0.5f, (FilterType) juce::jlimit (0, 2, (int) pFilterType->load()));
    }

    outRmsL.store (buffer.getRMSLevel (0, 0, n));
    outRmsR.store (buffer.getNumChannels() > 1 ? buffer.getRMSLevel (1, 0, n) : buffer.getRMSLevel (0, 0, n));
    const float pl = buffer.getMagnitude (0, 0, n);
    const float pr = buffer.getNumChannels() > 1 ? buffer.getMagnitude (1, 0, n) : pl;
    outPeakL.store (std::max (outPeakL.load(), pl));
    outPeakR.store (std::max (outPeakR.load(), pr));

    // ---- graphics latency: the graphs and meters above see the audio now, you hear it a little later ----
    const int dly = delaySamples.load();
    if (dly != lastDelaySamples) { delayBuf.clear(); delayWrite = 0; lastDelaySamples = dly; }
    if (dly > 0 && dly < delayBuf.getNumSamples() - n)
    {
        const int size = delayBuf.getNumSamples();
        for (int c = 0; c < std::min (2, buffer.getNumChannels()); ++c)
        {
            float* x = buffer.getWritePointer (c);
            float* d = delayBuf.getWritePointer (c);
            int w = delayWrite;
            for (int i = 0; i < n; ++i)
            {
                int rd = w - dly; if (rd < 0) rd += size;
                const float in = x[i];
                x[i] = d[rd];
                d[w] = in;
                if (++w == size) w = 0;
            }
        }
        delayWrite = (delayWrite + n) % size;
    }
}

// ---------------------------------------------------------------------------------------------------------------
int RefDeckProcessor::getNudgeSamples() const
{
    const double sr = currentRate.load() > 0 ? currentRate.load() : 48000.0;
    return (int) std::llround (nudgeMs.load() * 0.001 * sr);
}

void RefDeckProcessor::setNudgeSamples (int samples)
{
    const double sr = currentRate.load() > 0 ? currentRate.load() : 48000.0;
    nudgeMs.store ((float) (samples * 1000.0 / sr));
}

void RefDeckProcessor::setAlignActive (bool on)
{
    if (on) { nullValid.store (false); capFilled.store (0); }
    else alignListen.store (0);
    alignActive.store (on);
}

refdeck::AlignResult RefDeckProcessor::findAlignment()
{
    const double sr = currentRate.load() > 0 ? currentRate.load() : 48000.0;
    const int n = std::min (capFilled.load(), (int) (sr * 2.0));
    if (capA.empty() || n < (int) (sr * 0.5)) return {};
    capPaused.store (true);
    juce::Thread::sleep (30);   // let the audio thread finish the block it may be writing
    std::vector<float> a ((size_t) n), b ((size_t) n);
    const int mask = (int) capA.size() - 1, end = capWrite.load();
    for (int i = 0; i < n; ++i)
    {
        const int k = (end - n + i) & mask;
        a[(size_t) i] = capA[(size_t) k]; b[(size_t) i] = capB[(size_t) k];
    }
    capPaused.store (false);
    return refdeck::findAlignment (a.data(), b.data(), n, (int) (sr * 0.25));   // up to +-250 ms
}

void RefDeckProcessor::setGraphicsLatencyMs (float ms)
{
    graphicsLatencyMs.store (juce::jlimit (0.0f, 200.0f, ms));
    updateLatency();
}

void RefDeckProcessor::updateLatency()
{
    const double sr = currentRate.load() > 0 ? currentRate.load() : 48000.0;
    const int s = (int) std::lround (graphicsLatencyMs.load() * 0.001 * sr);
    delaySamples.store (s);
    if (getLatencySamples() != s) setLatencySamples (s);
}

// ---------------------------------------------------------------------------------------------------------------
RefTrackPtr RefDeckProcessor::makeTrack (const juce::File& f)
{
    auto t = std::make_shared<RefTrack>();
    t->file = f;
    t->name = f.getFileNameWithoutExtension();
    t->id = nextTrackId++;
    t->playMode.store (juce::jlimit (0, 3, (int) pPlayMode->load()));
    return t;
}

void RefDeckProcessor::addFiles (const juce::Array<juce::File>& files)
{
    for (auto& f : files)
    {
        if (f.isDirectory()) { addFolder (f); continue; }
        if (! f.existsAsFile() || formats.findFormatForFileExtension (f.getFileExtension()) == nullptr) continue;
        auto t = makeTrack (f);
        {
            std::lock_guard<std::mutex> lk (trackLock);
            tracks.push_back (t);
        }
        startLoad (t);
    }
    sendChangeMessage();
}

void RefDeckProcessor::addFolder (const juce::File& folder)
{
    auto files = folder.findChildFiles (juce::File::findFiles, false, formats.getWildcardForAllFormats());
    std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b)
               { return a.getFileName().compareNatural (b.getFileName()) < 0; });
    addFiles (files);
}

void RefDeckProcessor::startLoad (RefTrackPtr t)
{
    double rate = currentRate.load();
    if (rate <= 0) rate = 48000.0;
    const int gen = ++t->loadGeneration;
    if (t->audio == nullptr) t->state.store (RefTrack::Loading);   // a reload keeps playing the old audio until the new one is ready
    loader.addJob ([this, t, rate, gen] { if (gen == t->loadGeneration.load()) loadTrack (t, rate, gen); });
}

void RefDeckProcessor::loadTrack (RefTrackPtr t, double rate, int gen)
{
    auto fail = [this, &t] { t->state.store (RefTrack::Failed); sendChangeMessage(); };

    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (t->file));
    if (reader == nullptr || reader->lengthInSamples <= 0 || reader->sampleRate <= 0) { fail(); return; }

    t->formatName = reader->getFormatName();
    t->sourceRate = reader->sampleRate;
    t->bitDepth = (int) reader->bitsPerSample;
    t->numChannels = (int) reader->numChannels;
    t->isFloat = reader->usesFloatingPointData;
    t->fileBytes = t->file.getSize();

    bool stream = shouldStream (*t);
    if (stream && ! TrackAudio::cacheFolder().hasWriteAccess()) stream = false;   // no cache folder: keep it in RAM
    const juce::int64 srcLen = std::min<juce::int64> (reader->lengthInSamples, (juce::int64) ((stream ? kMaxStreamSeconds : kMaxSeconds) * reader->sampleRate));
    const double ratio = reader->sampleRate / rate;
    const bool same = std::abs (ratio - 1.0) < 1e-9;
    const juce::int64 outLen = same ? srcLen : (juce::int64) std::floor ((double) srcLen / ratio);
    if (outLen <= 0) { fail(); return; }
    // the sinc interpolator delays its output by its base latency (in input samples): render extra and drop them
    const int skip = same ? 0 : (int) std::lround (juce::WindowedSincInterpolator::getBaseLatency() / ratio);

    auto out = std::make_unique<TrackAudio>();
    out->length = outLen;
    std::unique_ptr<juce::FileOutputStream> fileL, fileR;
    juce::File cacheL, cacheR;
    if (stream)
    {
        const auto stem = juce::String::toHexString (juce::Random::getSystemRandom().nextInt64());
        cacheL = TrackAudio::cacheFolder().getChildFile (stem + "-L.f32");
        cacheR = TrackAudio::cacheFolder().getChildFile (stem + "-R.f32");
        fileL = std::make_unique<juce::FileOutputStream> (cacheL);
        fileR = std::make_unique<juce::FileOutputStream> (cacheR);
        if (fileL->failedToOpen() || fileR->failedToOpen())
        {
            fileL.reset(); fileR.reset(); cacheL.deleteFile(); cacheR.deleteFile();
            stream = false;   // fall back to RAM
        }
    }
    if (! stream)
    {
        out->ram = std::make_unique<juce::AudioBuffer<float>> (2, (int) outLen);
    }

    // decode and resample in chunks, so even long files never need the whole source in memory
    constexpr int chunkOut = 65536;
    const int chunkIn = (int) std::ceil (chunkOut * std::max (1.0, ratio)) + 64;
    juce::AudioBuffer<float> inBuf (2, chunkIn), outBuf (2, chunkOut);
    juce::WindowedSincInterpolator interp[2];
    juce::int64 inPos = 0, produced = 0, written = 0;
    const juce::int64 total = outLen + skip;
    while (produced < total)
    {
        if (t->cancelLoad.load() || gen != t->loadGeneration.load()) { fileL.reset(); fileR.reset(); cacheL.deleteFile(); cacheR.deleteFile(); return; }
        const int nOut = (int) std::min<juce::int64> (chunkOut, total - produced);
        const int nIn = same ? nOut : (int) std::ceil (nOut * ratio) + 32;
        inBuf.clear();
        const int readable = (int) juce::jlimit<juce::int64> (0, nIn, srcLen - inPos);   // past the end stays silent
        if (readable > 0 && ! reader->read (&inBuf, 0, readable, inPos, true, true)) { fileL.reset(); fileR.reset(); cacheL.deleteFile(); cacheR.deleteFile(); fail(); return; }
        if (reader->numChannels == 1) inBuf.copyFrom (1, 0, inBuf, 0, 0, nIn);
        if (same)
        {
            for (int c = 0; c < 2; ++c) outBuf.copyFrom (c, 0, inBuf, c, 0, nOut);
            inPos += nOut;
        }
        else
        {
            const int used = interp[0].process (ratio, inBuf.getReadPointer (0), outBuf.getWritePointer (0), nOut);
            interp[1].process (ratio, inBuf.getReadPointer (1), outBuf.getWritePointer (1), nOut);
            inPos += used;
        }
        // drop the interpolator's start-up delay, keep the rest
        const int from = (int) juce::jlimit<juce::int64> (0, nOut, skip - produced);
        const int count = (int) std::min<juce::int64> (nOut - from, outLen - written);
        if (count > 0)
        {
            if (stream)
            {
                fileL->write (outBuf.getReadPointer (0, from), (size_t) count * sizeof (float));
                fileR->write (outBuf.getReadPointer (1, from), (size_t) count * sizeof (float));
            }
            else
                for (int c = 0; c < 2; ++c) out->ram->copyFrom (c, (int) written, outBuf, c, from, count);
            written += count;
        }
        produced += nOut;
    }
    if (stream)
    {
        fileL->flush(); fileR->flush();
        const bool ok = ! fileL->getStatus().failed() && ! fileR->getStatus().failed();
        fileL.reset(); fileR.reset();
        if (ok)
        {
            out->mapL = std::make_unique<juce::MemoryMappedFile> (cacheL, juce::MemoryMappedFile::readOnly);
            out->mapR = std::make_unique<juce::MemoryMappedFile> (cacheR, juce::MemoryMappedFile::readOnly);
        }
        // the mapping stays valid after the file is removed, and the disk space comes back when it's closed
        cacheL.deleteFile(); cacheR.deleteFile();
        if (! ok || out->mapL->getData() == nullptr || out->mapR->getData() == nullptr
            || out->mapL->getSize() < (size_t) outLen * sizeof (float) || out->mapR->getSize() < (size_t) outLen * sizeof (float))
        { fail(); return; }   // e.g. the disk is full
        out->l = static_cast<const float*> (out->mapL->getData());
        out->r = static_cast<const float*> (out->mapR->getData());
    }
    else
    {
        out->l = out->ram->getReadPointer (0);
        out->r = out->ram->getReadPointer (1);
    }

    const juce::int64 len = out->length;
    if (t->thumbMin.empty())
    {
        const size_t np = (size_t) kThumbPoints;
        std::vector<float> mn (np, 0.0f), mx (np, 0.0f), lmn (np, 0.0f), lmx (np, 0.0f), rmn (np, 0.0f), rmx (np, 0.0f);
        const float* l = out->l;
        const float* r = out->r;
        for (int p = 0; p < kThumbPoints; ++p)
        {
            const juce::int64 s0 = (juce::int64) p * len / kThumbPoints, s1 = (juce::int64) (p + 1) * len / kThumbPoints;
            float lo = 0, hi = 0, llo = 0, lhi = 0, rlo = 0, rhi = 0;
            for (juce::int64 s = s0; s < s1; ++s)
            {
                const float v = 0.5f * (l[s] + r[s]);
                lo = std::min (lo, v); hi = std::max (hi, v);
                llo = std::min (llo, l[s]); lhi = std::max (lhi, l[s]);
                rlo = std::min (rlo, r[s]); rhi = std::max (rhi, r[s]);
            }
            const size_t k = (size_t) p;
            mn[k] = lo; mx[k] = hi; lmn[k] = llo; lmx[k] = lhi; rmn[k] = rlo; rmx[k] = rhi;
        }
        t->thumbMin = std::move (mn);  t->thumbMax = std::move (mx);
        t->thumbLMin = std::move (lmn); t->thumbLMax = std::move (lmx);
        t->thumbRMin = std::move (rmn); t->thumbRMax = std::move (rmx);
    }

    const auto ld = analyseOffline (out->l, out->r, len, rate);
    t->lufs.store (ld.integrated);
    t->truePeak.store (ld.truePeak);
    t->range.store (ld.range);
    t->lengthSec.store (len / rate);
    if (t->loopEndSec.load() <= 0.0) t->loopEndSec.store (len / rate);

    TrackAudioPtr previous;
    {
        std::lock_guard<std::mutex> lk (trackLock);
        if (gen != t->loadGeneration.load()) return;   // a newer load (other rate or storage) replaces this one
        previous = std::move (t->audio);
        t->audio = std::move (out);
        t->rate = rate;
        t->state.store (RefTrack::Ready);
    }
    previous.reset(); // freed outside the lock
    sendChangeMessage();
}

// ---- disk streaming ----------------------------------------------------------------------------------------------
bool RefDeckProcessor::shouldStream (const RefTrack& t) const
{
    const int s = t.storage.load();
    return s == 2 || (s == 0 && streamFromDisk.load());
}

bool RefDeckProcessor::loadStreamPreference()
{
    if (auto xml = juce::XmlDocument::parse (appSettingsFile())) return xml->getBoolAttribute ("streamFromDisk", true);
    return true;
}

void RefDeckProcessor::setStreamFromDisk (bool b)
{
    if (streamFromDisk.exchange (b) == b) return;
    std::unique_ptr<juce::XmlElement> xml (juce::XmlDocument::parse (appSettingsFile()));
    if (xml == nullptr) xml = std::make_unique<juce::XmlElement> ("RefDeckSettings");
    xml->setAttribute ("streamFromDisk", b);
    appSettingsFile().getParentDirectory().createDirectory();
    xml->writeTo (appSettingsFile());
    for (auto& t : getTracksSnapshot())
        if (t->storage.load() == 0 && t->state.load() == RefTrack::Ready) startLoad (t);
}

void RefDeckProcessor::setTrackStorage (int index, int storage)
{
    if (auto t = getTrack (index))
    {
        const bool was = shouldStream (*t);
        t->storage.store (juce::jlimit (0, 2, storage));
        if (shouldStream (*t) != was && t->state.load() == RefTrack::Ready) startLoad (t);
    }
}

RefDeckProcessor::MemoryUse RefDeckProcessor::getMemoryUse()
{
    MemoryUse m;
    std::lock_guard<std::mutex> lk (trackLock);
    for (auto& t : tracks)
        if (t->audio != nullptr)
        {
            if (t->audio->streamed()) { m.streamedBytes += t->audio->bytes(); ++m.streamed; }
            else                      { m.ramBytes += t->audio->bytes(); ++m.inRam; }
        }
    return m;
}

void RefDeckProcessor::prefetchStreamedAudio()
{
    // touch one value per memory page around everywhere the selected reference may play next:
    // the play position (ahead), the cue, the loop start and the sync start
    // copy what's needed under the lock (microseconds), then read the pages without it so the audio thread never waits
    RefTrackPtr t;
    TrackAudioPtr audio;
    {
        std::lock_guard<std::mutex> lk (trackLock);
        const int sel = (int) pRefSelect->load() - 1;
        if (sel < 0 || sel >= (int) tracks.size()) return;
        t = tracks[(size_t) sel];
        audio = t->audio;
    }
    if (t->state.load() != RefTrack::Ready || audio == nullptr || ! audio->streamed()) return;
    const auto& a = *audio;
    const double sr = t->rate;
    volatile float sink = 0.0f;
    auto touch = [&] (double fromSec, double toSec)
    {
        const juce::int64 s0 = juce::jlimit<juce::int64> (0, a.length, (juce::int64) (fromSec * sr));
        const juce::int64 s1 = juce::jlimit<juce::int64> (0, a.length, (juce::int64) (toSec * sr));
        for (juce::int64 i = s0; i < s1; i += 1024) sink = sink + a.l[i] + a.r[i];
    };
    const double now = (double) t->playPos.load() / sr;
    touch (now - 0.5, now + 8.0);
    touch (t->cueSec.load() - 0.2, t->cueSec.load() + 3.0);
    if (t->loopOn.load()) touch (t->loopStartSec.load() - 0.2, t->loopStartSec.load() + 3.0);
    const double start = t->useGlobalSync.load() ? syncStartSec.load() : t->syncStartSec.load();
    const double syncPos = hostTimeSec.load() - start + t->cueSec.load();
    touch (syncPos - 0.2, syncPos + 3.0);
    juce::ignoreUnused (sink);
}

std::vector<RefTrackPtr> RefDeckProcessor::getTracksSnapshot()
{
    std::lock_guard<std::mutex> lk (trackLock);
    return tracks;
}

int RefDeckProcessor::getNumTracks()
{
    std::lock_guard<std::mutex> lk (trackLock);
    return (int) tracks.size();
}

RefTrackPtr RefDeckProcessor::getTrack (int index)
{
    std::lock_guard<std::mutex> lk (trackLock);
    return index >= 0 && index < (int) tracks.size() ? tracks[(size_t) index] : nullptr;
}

void RefDeckProcessor::removeTrack (int index)
{
    RefTrackPtr removed;
    const int sel = getSelectedIndex();
    {
        std::lock_guard<std::mutex> lk (trackLock);
        if (index < 0 || index >= (int) tracks.size()) return;
        removed = tracks[(size_t) index];
        removed->cancelLoad.store (true);
        tracks.erase (tracks.begin() + index);
    }
    if (index < sel) selectTrack (sel - 1);
    removed.reset();
    sendChangeMessage();
}

void RefDeckProcessor::removeAllTracks()
{
    std::vector<RefTrackPtr> old;
    {
        std::lock_guard<std::mutex> lk (trackLock);
        old.swap (tracks);
    }
    old.clear();
    selectTrack (0);
    sendChangeMessage();
}

void RefDeckProcessor::moveTrack (int from, int to)
{
    const int sel = getSelectedIndex();
    int newSel = sel;
    {
        std::lock_guard<std::mutex> lk (trackLock);
        const int n = (int) tracks.size();
        if (from < 0 || from >= n) return;
        to = juce::jlimit (0, n - 1, to);
        if (from == to) return;
        auto t = tracks[(size_t) from];
        tracks.erase (tracks.begin() + from);
        tracks.insert (tracks.begin() + to, t);
        if (sel == from) newSel = to;
        else if (from < sel && to >= sel) newSel = sel - 1;
        else if (from > sel && to <= sel) newSel = sel + 1;
    }
    // the audio thread follows track ids, so the selected reference keeps playing through a reorder
    if (newSel != sel) selectTrack (newSel);
    sendChangeMessage();
}

void RefDeckProcessor::sortTracks (bool byLoudness)
{
    const auto selTrack = getTrack (getSelectedIndex());
    {
        std::lock_guard<std::mutex> lk (trackLock);
        std::stable_sort (tracks.begin(), tracks.end(), [byLoudness] (const RefTrackPtr& a, const RefTrackPtr& b)
        {
            if (byLoudness) return a->lufs.load() > b->lufs.load();
            return a->name.compareNatural (b->name) < 0;
        });
    }
    if (selTrack != nullptr)
    {
        auto snap = getTracksSnapshot();
        for (int i = 0; i < (int) snap.size(); ++i) if (snap[(size_t) i] == selTrack) selectTrack (i);
    }
    sendChangeMessage();
}

int RefDeckProcessor::getSelectedIndex() const { return (int) pRefSelect->load() - 1; }

void RefDeckProcessor::selectTrack (int index)
{
    if (auto* p = apvts.getParameter (ParamIDs::refSelect))
    {
        const int v = juce::jlimit (1, 64, index + 1);
        p->beginChangeGesture();
        p->setValueNotifyingHost (p->convertTo0to1 ((float) v));
        p->endChangeGesture();
    }
    if (matchMode.load() == (int) MatchMode::AToB && std::abs (matchGainA.load()) > 0.001f)
        applyMatch(); // A follows whichever reference is selected
}

void RefDeckProcessor::setMonitorB (bool b)
{
    if (auto* p = apvts.getParameter (ParamIDs::monitorB))
    {
        p->beginChangeGesture();
        p->setValueNotifyingHost (b ? 1.0f : 0.0f);
        p->endChangeGesture();
    }
}

bool RefDeckProcessor::isMonitoringB() const { return pMonitorB->load() > 0.5f; }

void RefDeckProcessor::requestSeek (double seconds)
{
    const double sr = currentRate.load() > 0 ? currentRate.load() : 48000.0;
    seekRequest.store ((juce::int64) std::max (0.0, seconds * sr));
}

void RefDeckProcessor::setSyncStartHere() { setSyncStart (hostTimeSec.load()); }

// The selected track's Sync start: the shared Global offset, or its own
double RefDeckProcessor::getSyncStart()
{
    auto t = getTrack (getSelectedIndex());
    return (t == nullptr || t->useGlobalSync.load()) ? syncStartSec.load() : t->syncStartSec.load();
}

void RefDeckProcessor::setSyncStart (double sec)
{
    sec = std::max (0.0, sec);
    auto t = getTrack (getSelectedIndex());
    if (t == nullptr || t->useGlobalSync.load()) syncStartSec.store (sec);
    else t->syncStartSec.store (sec);
}

void RefDeckProcessor::setUseGlobalSync (bool global)
{
    if (auto t = getTrack (getSelectedIndex()))
    {
        if (! global && t->useGlobalSync.load()) t->syncStartSec.store (t->syncStartSec.load() > 0.0 ? t->syncStartSec.load() : syncStartSec.load());
        t->useGlobalSync.store (global);
    }
}

bool RefDeckProcessor::applyMatch() { return applyMatch (isMatchAll()); }

bool RefDeckProcessor::applyMatch (bool all)
{
    auto snap = getTracksSnapshot();
    std::vector<float> ref;
    for (auto& t : snap) ref.push_back (t->state.load() == RefTrack::Ready ? t->lufs.load() : -100.0f);
    const auto r = computeMatch ((MatchMode) matchMode.load(), meterA.getIntegrated(), ref, getSelectedIndex(), targetLufs.load(), all);
    if (! r.ok) return false;
    matchGainA.store (r.mixGainDb);
    for (size_t i = 0; i < snap.size(); ++i) if (r.applies[i]) snap[i]->matchGainDb.store (r.refGainDb[i]);
    syncParamsFromSelectedTrack();
    sendChangeMessage();
    return true;
}

void RefDeckProcessor::clearMatch()
{
    matchGainA.store (0.0f);
    for (auto& t : getTracksSnapshot()) t->matchGainDb.store (0.0f);
    sendChangeMessage();
}

void RefDeckProcessor::editorClosing()
{
    if (revertToAOnClose.load()) setMonitorB (false);
}

// ---------------------------------------------------------------------------------------------------------------
void RefDeckProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    auto state = apvts.copyState();
    auto tracksTree = tracksToTree();
    juce::ValueTree settings ("Settings");
    settings.setProperty ("matchMode", matchMode.load(), nullptr);
    settings.setProperty ("targetLufs", targetLufs.load(), nullptr);
    settings.setProperty ("syncStart", syncStartSec.load(), nullptr);
    settings.setProperty ("nudgeMs", nudgeMs.load(), nullptr);
    settings.setProperty ("graphicsLatencyMs", graphicsLatencyMs.load(), nullptr);
    settings.setProperty ("revertToA", revertToAOnClose.load(), nullptr);
    settings.setProperty ("matchA", matchGainA.load(), nullptr);
    settings.setProperty ("resetOnTrack", resetAnalysisOnTrackChange.load(), nullptr);
    settings.setProperty ("setName", currentSetName, nullptr);
    settings.setProperty ("setFile", currentSetFile.getFullPathName(), nullptr);
    saveLanes();
    if (lanesId.isNotEmpty()) settings.setProperty ("lanesId", lanesId, nullptr);
    if (juce::MessageManager::getInstanceWithoutCreating() != nullptr && juce::MessageManager::getInstance()->isThisTheMessageThread())
        settings.setProperty ("laneSources", laneSources.joinIntoString ("\n"), nullptr);
    state.appendChild (tracksTree, nullptr);
    state.appendChild (settings, nullptr);
    if (juce::MessageManager::getInstanceWithoutCreating() != nullptr
        && juce::MessageManager::getInstance()->isThisTheMessageThread())
        state.appendChild (uiState.createCopy(), nullptr);

    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, dest);
}

void RefDeckProcessor::setStateInformation (const void* data, int size)
{
    auto xml = getXmlFromBinary (data, size);
    if (xml == nullptr) return;
    auto state = juce::ValueTree::fromXml (*xml);
    if (! state.isValid()) return;

    auto tracksTree = state.getChildWithName ("Tracks").createCopy();
    auto settings = state.getChildWithName ("Settings").createCopy();
    auto ui = state.getChildWithName ("UI").createCopy();
    for (auto name : { "Tracks", "Settings", "UI" })
        state.removeChild (state.getChildWithName (name), nullptr);
    apvts.replaceState (state);

    if (settings.isValid())
    {
        matchMode.store (settings.getProperty ("matchMode", 0));
        targetLufs.store (settings.getProperty ("targetLufs", -14.0f));
        syncStartSec.store (settings.getProperty ("syncStart", 0.0));
        nudgeMs.store (settings.getProperty ("nudgeMs", 0.0f));
        setGraphicsLatencyMs (settings.getProperty ("graphicsLatencyMs", 0.0f));
        revertToAOnClose.store (settings.getProperty ("revertToA", false));
        matchGainA.store (settings.getProperty ("matchA", 0.0f));
        resetAnalysisOnTrackChange.store (settings.getProperty ("resetOnTrack", false));
        currentSetName = settings.getProperty ("setName").toString();
        currentSetFile = juce::File (settings.getProperty ("setFile").toString());
        const auto id = settings.getProperty ("lanesId").toString();
        if (id.isNotEmpty() && id != lanesId) { lanesId = id; loadLanes(); }
        if (settings.hasProperty ("laneSources"))
            laneSources = juce::StringArray::fromLines (settings.getProperty ("laneSources").toString());
    }
    if (ui.isValid()) uiState = ui;

    stateWasSet = true;
    loadTracksFromTree (tracksTree);
}

juce::AudioProcessorEditor* RefDeckProcessor::createEditor() { return new RefDeckEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new RefDeckProcessor(); }

// ---------------------------------------------------------------------------------------------------------------
// Tracks <-> ValueTree (sessions and reference sets)
juce::ValueTree RefDeckProcessor::tracksToTree (const juce::File& relativeTo)
{
    juce::ValueTree tracksTree ("Tracks");
    for (auto& t : getTracksSnapshot())
    {
        juce::ValueTree c ("Track");
        c.setProperty ("path", t->file.getFullPathName(), nullptr);
        if (relativeTo != juce::File())
            c.setProperty ("rel", t->file.getRelativePathFrom (relativeTo.getParentDirectory()), nullptr);
        c.setProperty ("cue", t->cueSec.load(), nullptr);
        juce::StringArray cues;
        for (int k = 0; k < RefTrack::kCues; ++k) cues.add (juce::String (t->cues[k].load(), 4));
        c.setProperty ("cues", cues.joinIntoString (","), nullptr);
        c.setProperty ("activeCue", t->activeCue.load(), nullptr);
        c.setProperty ("loopStart", t->loopStartSec.load(), nullptr);
        c.setProperty ("loopEnd", t->loopEndSec.load(), nullptr);
        c.setProperty ("loopOn", t->loopOn.load(), nullptr);
        c.setProperty ("match", t->matchGainDb.load(), nullptr);
        c.setProperty ("mode", t->playMode.load(), nullptr);
        c.setProperty ("globalSync", t->useGlobalSync.load(), nullptr);
        if (t->storage.load() != 0) c.setProperty ("storage", t->storage.load(), nullptr);
        c.setProperty ("syncStart", t->syncStartSec.load(), nullptr);
        tracksTree.appendChild (c, nullptr);
    }
    return tracksTree;
}

void RefDeckProcessor::loadTracksFromTree (const juce::ValueTree& tracksTree, const juce::File& relativeTo)
{
    std::vector<RefTrackPtr> fresh;
    for (auto c : tracksTree)
    {
        juce::File f (c.getProperty ("path").toString());
        // an archived or moved set: try the path relative to the set file
        if (! f.existsAsFile() && relativeTo != juce::File() && c.hasProperty ("rel"))
        {
            auto rel = relativeTo.getParentDirectory().getChildFile (c.getProperty ("rel").toString());
            if (rel.existsAsFile()) f = rel;
        }
        auto t = makeTrack (f);
        t->cueSec.store (c.getProperty ("cue", 0.0));
        auto cues = juce::StringArray::fromTokens (c.getProperty ("cues").toString(), ",", "");
        if (cues.size() == RefTrack::kCues)
            for (int k = 0; k < RefTrack::kCues; ++k) t->cues[k].store (cues[k].getDoubleValue());
        else
            t->cues[0].store (t->cueSec.load());   // sessions from before multiple cues
        t->activeCue.store (juce::jlimit (0, RefTrack::kCues - 1, (int) c.getProperty ("activeCue", 0)));
        t->loopStartSec.store (c.getProperty ("loopStart", 0.0));
        t->loopEndSec.store (c.getProperty ("loopEnd", 0.0));
        t->loopOn.store (c.getProperty ("loopOn", false));
        t->matchGainDb.store (c.getProperty ("match", 0.0f));
        t->playMode.store (juce::jlimit (0, 3, (int) c.getProperty ("mode", (int) pPlayMode->load())));
        t->useGlobalSync.store (c.getProperty ("globalSync", true));
        t->storage.store (juce::jlimit (0, 2, (int) c.getProperty ("storage", 0)));
        t->syncStartSec.store (c.getProperty ("syncStart", 0.0));
        fresh.push_back (t);
    }
    std::vector<RefTrackPtr> old;
    {
        std::lock_guard<std::mutex> lk (trackLock);
        old.swap (tracks);
        tracks = fresh;
    }
    for (auto& t : old) t->cancelLoad.store (true);
    old.clear();
    for (auto& t : fresh)
    {
        if (t->file.existsAsFile()) startLoad (t);
        else t->state.store (RefTrack::Failed);
    }
    ++missingGeneration;
    pendingTrackChange.store (true);
    triggerAsyncUpdate();
    sendChangeMessage();
}

juce::File RefDeckProcessor::setsFolder()
{
    auto d = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("RefDeck").getChildFile ("Reference Sets");
    d.createDirectory();
    return d;
}

juce::File RefDeckProcessor::appSettingsFile()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("RefDeck").getChildFile ("Settings.xml");
}

bool RefDeckProcessor::loadDefaultSetInNewInstances()
{
    if (auto xml = juce::XmlDocument::parse (appSettingsFile())) return xml->getBoolAttribute ("loadDefaultSet", false);
    return false;
}

void RefDeckProcessor::setLoadDefaultSetInNewInstances (bool b)
{
    std::unique_ptr<juce::XmlElement> xml (juce::XmlDocument::parse (appSettingsFile()));
    if (xml == nullptr) xml = std::make_unique<juce::XmlElement> ("RefDeckSettings");
    xml->setAttribute ("loadDefaultSet", b);
    appSettingsFile().getParentDirectory().createDirectory();
    xml->writeTo (appSettingsFile());
}

// ---- Defaults for new instances (stored in Settings.xml as a <Defaults> element) ---------------------------------
static bool isTransientParam (const juce::String& id)
{
    // per-session / per-moment controls are never part of the defaults
    return id == ParamIDs::monitorB || id == ParamIDs::refSelect || id == ParamIDs::manualPlay
        || id == ParamIDs::matchSelectedTrig || id == ParamIDs::matchAllTrig || id == ParamIDs::cueSelect
        || id == ParamIDs::trackGain || id == ParamIDs::filterOn || id == ParamIDs::filterPreset;
}

void RefDeckProcessor::saveUserDefaults()
{
    std::unique_ptr<juce::XmlElement> xml (juce::XmlDocument::parse (appSettingsFile()));
    if (xml == nullptr) xml = std::make_unique<juce::XmlElement> ("RefDeckSettings");
    xml->deleteAllChildElementsWithTagName ("Defaults");
    auto* d = xml->createNewChildElement ("Defaults");
    auto* params = d->createNewChildElement ("Params");
    for (auto* p : getParameters())
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (p))
            if (! isTransientParam (rp->getParameterID()))
                params->setAttribute (rp->getParameterID(), rp->convertFrom0to1 (rp->getValue()));
    auto* s = d->createNewChildElement ("Settings");
    s->setAttribute ("matchMode", matchMode.load());
    s->setAttribute ("targetLufs", targetLufs.load());
    s->setAttribute ("nudgeMs", nudgeMs.load());
    s->setAttribute ("graphicsLatencyMs", graphicsLatencyMs.load());
    s->setAttribute ("revertToA", revertToAOnClose.load());
    s->setAttribute ("resetOnTrack", resetAnalysisOnTrackChange.load());
    if (auto ui = uiState.createXml()) d->addChildElement (ui.release());
    appSettingsFile().getParentDirectory().createDirectory();
    xml->writeTo (appSettingsFile());
}

void RefDeckProcessor::clearUserDefaults()
{
    if (auto xml = juce::XmlDocument::parse (appSettingsFile()))
    {
        xml->deleteAllChildElementsWithTagName ("Defaults");
        xml->writeTo (appSettingsFile());
    }
}

bool RefDeckProcessor::hasUserDefaults()
{
    if (auto xml = juce::XmlDocument::parse (appSettingsFile())) return xml->getChildByName ("Defaults") != nullptr;
    return false;
}

void RefDeckProcessor::applyUserDefaults()
{
    auto xml = juce::XmlDocument::parse (appSettingsFile());
    if (xml == nullptr) return;
    auto* d = xml->getChildByName ("Defaults");
    if (d == nullptr) return;
    if (auto* params = d->getChildByName ("Params"))
        for (auto* p : getParameters())
            if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (p))
                if (! isTransientParam (rp->getParameterID()) && params->hasAttribute (rp->getParameterID()))
                    rp->setValueNotifyingHost (rp->convertTo0to1 ((float) params->getDoubleAttribute (rp->getParameterID())));
    if (auto* s = d->getChildByName ("Settings"))
    {
        matchMode.store (s->getIntAttribute ("matchMode", matchMode.load()));
        targetLufs.store ((float) s->getDoubleAttribute ("targetLufs", targetLufs.load()));
        nudgeMs.store ((float) s->getDoubleAttribute ("nudgeMs", nudgeMs.load()));
        setGraphicsLatencyMs ((float) s->getDoubleAttribute ("graphicsLatencyMs", graphicsLatencyMs.load()));
        revertToAOnClose.store (s->getBoolAttribute ("revertToA", revertToAOnClose.load()));
        resetAnalysisOnTrackChange.store (s->getBoolAttribute ("resetOnTrack", resetAnalysisOnTrackChange.load()));
    }
    if (auto* ui = d->getChildByName ("UI"))
        uiState = juce::ValueTree::fromXml (*ui);
}

bool RefDeckProcessor::saveSet (const juce::File& f)
{
    juce::ValueTree set ("RefDeckSet");
    set.setProperty ("name", f.getFileNameWithoutExtension(), nullptr);
    set.appendChild (tracksToTree (f), nullptr);
    f.getParentDirectory().createDirectory();
    auto xml = set.createXml();
    if (xml == nullptr || ! xml->writeTo (f)) return false;
    currentSetName = f.getFileNameWithoutExtension();
    currentSetFile = f;
    sendChangeMessage();
    return true;
}

bool RefDeckProcessor::loadSet (const juce::File& f)
{
    auto xml = juce::XmlDocument::parse (f);
    if (xml == nullptr) return false;
    auto set = juce::ValueTree::fromXml (*xml);
    auto tracksTree = set.getChildWithName ("Tracks");
    if (! set.hasType ("RefDeckSet") || ! tracksTree.isValid()) return false;
    currentSetName = f.getFileNameWithoutExtension();
    currentSetFile = f;
    loadTracksFromTree (tracksTree, f);
    selectTrack (0);
    return true;
}

// Copies every reference into <dest>/Audio and writes a set file next to it, on a background thread.
void RefDeckProcessor::archiveSet (const juce::File& destFolder, std::function<void (juce::String)> onDone)
{
    if (archiving.exchange (true)) return;
    if (archiveThread != nullptr) archiveThread->stopThread (5000);

    struct Job { juce::File src; juce::String name; };
    std::vector<Job> jobs;
    for (auto& t : getTracksSnapshot()) jobs.push_back ({ t->file, t->name });
    auto tracksTree = tracksToTree();
    const juce::String setName = currentSetName.isNotEmpty() ? currentSetName : juce::String ("RefDeck set");

    struct ArchiveThread : juce::Thread
    {
        ArchiveThread (RefDeckProcessor& p, juce::File d, std::vector<Job> j, juce::ValueTree t, juce::String n, std::function<void (juce::String)> cb)
            : juce::Thread ("RefDeck archive"), proc (p), dest (d), jobs (std::move (j)), tree (t), setName (n), done (std::move (cb)) {}

        void run() override
        {
            auto audio = dest.getChildFile ("Audio");
            audio.createDirectory();
            int copied = 0, missing = 0;
            for (size_t i = 0; i < jobs.size() && ! threadShouldExit(); ++i)
            {
                const auto status = "Archiving " + juce::String ((int) i + 1) + " of " + juce::String ((int) jobs.size()) + "...";
                juce::MessageManager::callAsync ([&p = proc, status] { p.archiveStatus = status; p.sendChangeMessage(); });
                auto target = audio.getChildFile (jobs[i].src.getFileName());
                if (target.exists() && target != jobs[i].src) target = target.getNonexistentSibling();
                if (jobs[i].src.existsAsFile() && jobs[i].src.copyFileTo (target))
                {
                    tree.getChild ((int) i).setProperty ("path", target.getFullPathName(), nullptr);
                    ++copied;
                }
                else ++missing;
            }
            auto setFile = dest.getChildFile (juce::File::createLegalFileName (setName) + ".refdeckset");
            for (auto c : tree)
                c.setProperty ("rel", juce::File (c.getProperty ("path").toString()).getRelativePathFrom (dest), nullptr);
            juce::ValueTree set ("RefDeckSet");
            set.setProperty ("name", setName, nullptr);
            set.appendChild (tree, nullptr);
            if (auto xml = set.createXml()) xml->writeTo (setFile);
            const auto msg = "Archived " + juce::String (copied) + " file" + (copied == 1 ? "" : "s") + (missing > 0 ? ", " + juce::String (missing) + " missing" : juce::String());
            auto cb = done;
            juce::MessageManager::callAsync ([&p = proc, msg, cb, setFile]
            {
                p.archiving.store (false);
                p.archiveStatus.clear();
                p.sendChangeMessage();
                setFile.revealToUser();
                if (cb) cb (msg);
            });
        }

        RefDeckProcessor& proc;
        juce::File dest;
        std::vector<Job> jobs;
        juce::ValueTree tree;
        juce::String setName;
        std::function<void (juce::String)> done;
    };

    archiveThread = std::make_unique<ArchiveThread> (*this, destFolder, std::move (jobs), tracksTree, setName, std::move (onDone));
    archiveThread->startThread();
}

// ---------------------------------------------------------------------------------------------------------------
// Per-track settings
void RefDeckProcessor::setTrackPlayMode (int index, PlayMode m)
{
    if (auto t = getTrack (index)) t->playMode.store ((int) m);
    if (index == getSelectedIndex()) syncParamsFromSelectedTrack();
}

void RefDeckProcessor::applyPlayModeToAll()
{
    const int m = juce::jlimit (0, 3, (int) pPlayMode->load());
    for (auto& t : getTracksSnapshot()) t->playMode.store (m);
    sendChangeMessage();
}

void RefDeckProcessor::clearTrackSettings (int index)
{
    auto t = getTrack (index);
    if (t == nullptr) return;
    t->cues[0].store (0.0);
    for (int k = 1; k < RefTrack::kCues; ++k) t->cues[k].store (-1.0);
    t->activeCue.store (0);
    t->cueSec.store (0.0);
    t->loopOn.store (false);
    t->loopStartSec.store (0.0);
    t->loopEndSec.store (t->lengthSec.load());
    t->matchGainDb.store (0.0f);
    t->playMode.store (juce::jlimit (0, 3, (int) pPlayMode->load()));
    if (index == getSelectedIndex()) syncParamsFromSelectedTrack();
    sendChangeMessage();
}

void RefDeckProcessor::replaceTrackFile (int index, const juce::File& f, bool keepSettings)
{
    auto old = getTrack (index);
    if (old == nullptr) return;
    auto t = makeTrack (f);
    if (keepSettings)
    {
        for (int k = 0; k < RefTrack::kCues; ++k) t->cues[k].store (old->cues[k].load());
        t->activeCue.store (old->activeCue.load());
        t->cueSec.store (old->cueSec.load());
        t->loopOn.store (old->loopOn.load());
        t->loopStartSec.store (old->loopStartSec.load());
        t->loopEndSec.store (old->loopEndSec.load());
        t->matchGainDb.store (old->matchGainDb.load());
        t->playMode.store (old->playMode.load());
        t->useGlobalSync.store (old->useGlobalSync.load());
        t->storage.store (old->storage.load());
        t->syncStartSec.store (old->syncStartSec.load());
    }
    {
        std::lock_guard<std::mutex> lk (trackLock);
        if (index < (int) tracks.size()) tracks[(size_t) index] = t;
    }
    old.reset();
    startLoad (t);
    if (index == getSelectedIndex()) syncParamsFromSelectedTrack();
    sendChangeMessage();
}

void RefDeckProcessor::relinkTrack (int index, const juce::File& f) { replaceTrackFile (index, f, true); }

int RefDeckProcessor::countMissing()
{
    int n = 0;
    for (auto& t : getTracksSnapshot()) if (t->state.load() == RefTrack::Failed && ! t->file.existsAsFile()) ++n;
    return n;
}

// ---------------------------------------------------------------------------------------------------------------
// Host automation of the "selected track" parameters, triggers and presets (handled on the message thread)
void RefDeckProcessor::parameterChanged (const juce::String& id, float)
{
    if (syncingParams) return;   // our own update of the mirrored parameters
    if (id == ParamIDs::refSelect)             pendingTrackChange.store (true);
    else if (id == ParamIDs::playMode)         pendingMode.store (true);
    else if (id == ParamIDs::trackGain)        pendingGain.store (true);
    else if (id == ParamIDs::cueSelect)        pendingCue.store (true);
    else if (id == ParamIDs::matchSelectedTrig) pendingMatchSel.store (true);
    else if (id == ParamIDs::matchAllTrig)     pendingMatchAll.store (true);
    else if (id == ParamIDs::filterPreset)     pendingPreset.store (true);
    triggerAsyncUpdate();
}

void RefDeckProcessor::syncParamsFromSelectedTrack()
{
    auto t = getTrack (getSelectedIndex());
    if (t == nullptr) return;
    const juce::ScopedValueSetter<bool> guard (syncingParams, true);
    auto set = [this] (const char* id, float plain)
    {
        if (auto* p = apvts.getParameter (id))
        {
            const float v = p->convertTo0to1 (plain);
            if (std::abs (p->getValue() - v) > 1.0e-5f) p->setValueNotifyingHost (v);
        }
    };
    set (ParamIDs::playMode, (float) t->playMode.load());
    set (ParamIDs::trackGain, t->matchGainDb.load());
    set (ParamIDs::cueSelect, (float) (t->activeCue.load() + 1));
}

void RefDeckProcessor::handleAsyncUpdate()
{
    auto t = getTrack (getSelectedIndex());
    if (pendingTrackChange.exchange (false)) syncParamsFromSelectedTrack();
    if (pendingMode.exchange (false) && t != nullptr) t->playMode.store (juce::jlimit (0, 3, (int) pPlayMode->load()));
    if (pendingGain.exchange (false) && t != nullptr) t->matchGainDb.store (apvts.getRawParameterValue (ParamIDs::trackGain)->load());
    if (pendingCue.exchange (false) && t != nullptr)
    {
        if (t->selectCue ((int) apvts.getRawParameterValue (ParamIDs::cueSelect)->load() - 1)) requestSeek (t->cueSec.load());
        else syncParamsFromSelectedTrack();
    }
    // momentary triggers: act on the rising edge
    if (pendingMatchSel.exchange (false))
    {
        const float v = apvts.getRawParameterValue (ParamIDs::matchSelectedTrig)->load();
        if (v > 0.5f && lastMatchSelParam <= 0.5f) applyMatch (false);
        lastMatchSelParam = v;
    }
    if (pendingMatchAll.exchange (false))
    {
        const float v = apvts.getRawParameterValue (ParamIDs::matchAllTrig)->load();
        if (v > 0.5f && lastMatchAllParam <= 0.5f) applyMatch (true);
        lastMatchAllParam = v;
    }
    if (pendingPreset.exchange (false))
    {
        const int i = (int) apvts.getRawParameterValue (ParamIDs::filterPreset)->load();
        auto setP = [this] (const char* id, float plain)
        {
            if (auto* p = apvts.getParameter (id)) p->setValueNotifyingHost (p->convertTo0to1 (plain));
        };
        if (i == 0) setP (ParamIDs::filterOn, 0.0f);
        else if (i == 6) { setP (ParamIDs::filterType, 0.0f); setP (ParamIDs::filterWidth, 2.0f); setP (ParamIDs::filterOn, 1.0f); }
        else
        {
            // named band edges as edited on the Playback page (factory values otherwise)
            double lo[] = { 20, 60, 250, 800, 3000 }, hi[] = { 60, 250, 800, 3000, 20000 };
            auto parts = juce::StringArray::fromTokens (uiState.getProperty ("namedBands").toString(), ",", "");
            if (parts.size() == 5)
                for (int k = 0; k < 5; ++k)
                {
                    const double l = parts[k].upToFirstOccurrenceOf ("-", false, false).getDoubleValue();
                    const double h = parts[k].fromFirstOccurrenceOf ("-", false, false).getDoubleValue();
                    if (l > 0 && h > l) { lo[k] = l; hi[k] = h; }
                }
            const double l = lo[i - 1], h = std::max (hi[i - 1], lo[i - 1] * 2.0);
            setP (ParamIDs::filterType, 0.0f);
            setP (ParamIDs::filterWidth, (float) juce::jlimit (1.0, 10.0, std::log2 (h / l)));
            setP (ParamIDs::filterFreq, (float) juce::jlimit (20.0, 20000.0, std::sqrt (l * h)));
            setP (ParamIDs::filterOn, 1.0f);
        }
    }
}

void RefDeckProcessor::timerCallback()
{
    stopTimer();
    // a brand-new instance (no session recalled) can start with the default reference set
    if (! stateWasSet && getNumTracks() == 0 && loadDefaultSetInNewInstances() && defaultSetFile().existsAsFile())
        loadSet (defaultSetFile());
}

// ---------------------------------------------------------------------------------------------------------------
// Lanes page
void RefDeckProcessor::drainMainLanes (refdeck::LaneStore& store)
{
    const auto now = refdeck::bus::nowMs();
    int s1, n1, s2, n2;
    mainLaneFifo.prepareToRead (mainLaneFifo.getNumReady(), s1, n1, s2, n2);
    if (! phaseEngine.lanesPaused.load())
    {
        for (int i = 0; i < n1; ++i) store.add (refdeck::LaneStore::kMainName, mainLaneBuf[(size_t) (s1 + i)].first, mainLaneBuf[(size_t) (s1 + i)].second, 0, true, now);
        for (int i = 0; i < n2; ++i) store.add (refdeck::LaneStore::kMainName, mainLaneBuf[(size_t) (s2 + i)].first, mainLaneBuf[(size_t) (s2 + i)].second, 0, true, now);
    }
    mainLaneFifo.finishedRead (n1 + n2);
}

void RefDeckProcessor::startNewLanesHistory()
{
    laneStore.clear();
    laneStore.clearSnapshot();
    lanesId = juce::Uuid().toDashedString();
    lanesSavedGen = 0;
}

juce::File RefDeckProcessor::lanesFile() const
{
    return PhaseEngine::supportDir().getChildFile ("Lanes").getChildFile (lanesId + ".rdlanes");
}

void RefDeckProcessor::saveLanes()
{
    const auto g = laneStore.gen();
    if (g == lanesSavedGen) return;
    if (lanesId.isEmpty()) lanesId = juce::Uuid().toDashedString();
    const auto data = laneStore.serialise();
    auto f = lanesFile();
    f.getParentDirectory().createDirectory();
    juce::MemoryOutputStream mo;
    {
        juce::GZIPCompressorOutputStream gz (mo, 6);
        gz.write (data.data(), data.size());
    }
    if (f.replaceWithData (mo.getData(), mo.getDataSize())) lanesSavedGen = g;
}

void RefDeckProcessor::loadLanes()
{
    auto f = lanesFile();
    juce::MemoryBlock mb;
    if (! f.existsAsFile() || ! f.loadFileAsData (mb)) return;
    juce::MemoryInputStream mi (mb, false);
    juce::GZIPDecompressorInputStream gz (mi);
    juce::MemoryBlock raw;
    gz.readIntoMemoryBlock (raw);
    if (laneStore.deserialise (std::string ((const char*) raw.getData(), raw.getSize())))
        lanesSavedGen = laneStore.gen();
}

void RefDeckProcessor::clearLanes()
{
    laneStore.clear();
}

void RefDeckProcessor::requestReferenceLanes()
{
    for (auto& t : getTracksSnapshot())
    {
        if (t->state.load() != RefTrack::Ready) continue;
        auto audio = getTrackAudio (t);
        if (audio == nullptr || audio->length <= 0 || audio->l == nullptr) continue;
        const auto name = refLaneName (*t);
        auto it = refLaneDone.find (name);
        if (it != refLaneDone.end() && it->second == audio->length && laneStore.has (name.toStdString())) continue;
        refLaneDone[name] = audio->length;
        const double rate = t->rate;
        loader.addJob ([this, audio, rate, key = name.toStdString()]
        {
            refdeck::LaneFrameBuilder b;
            b.prepare (rate);
            std::vector<refdeck::LaneFrame> frames;
            const juce::int64 n = audio->length;
            const float* R = audio->r != nullptr ? audio->r : audio->l;
            for (juce::int64 p = 0; p < n; p += 4096)
            {
                const int len = (int) std::min<juce::int64> (4096, n - p);
                b.push (audio->l + p, R + p, len, p, [&frames] (juce::int64 idx, const refdeck::LaneFrame& f)
                {
                    if (idx < 0 || idx >= refdeck::kLaneMaxFrames) return;
                    if ((juce::int64) frames.size() <= idx) frames.resize ((size_t) idx + 1);
                    frames[(size_t) idx] = f;
                });
            }
            laneStore.setReference (key, std::move (frames));
        });
    }
}

RefTrackPtr RefDeckProcessor::findTrackForLane (const juce::String& laneName)
{
    for (auto& t : getTracksSnapshot()) if (refLaneName (*t) == laneName) return t;
    return nullptr;
}

double RefDeckProcessor::refLaneOffset (const RefTrack& t)
{
    const double start = t.useGlobalSync.load() ? syncStartSec.load() : t.syncStartSec.load();
    return t.cueSec.load() - start + nudgeMs.load() * 0.001;
}
