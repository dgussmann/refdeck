#include "PluginEditor.h"

namespace
{
    const juce::Point<int> kSizes[] = { { 980, 620 }, { 1160, 720 }, { 1380, 850 }, { 1640, 1000 } };
    const juce::Point<int> kCompactSize { 760, 128 };
    struct Target { float lufs; const char* label; };
    const Target kTargets[] = {
        { -8,  "-8 LUFS  (club / very loud master)" },
        { -9,  "-9 LUFS" },
        { -10, "-10 LUFS" },
        { -11, "-11 LUFS  (Spotify Loud setting)" },
        { -12, "-12 LUFS" },
        { -13, "-13 LUFS" },
        { -14, "-14 LUFS  (Spotify, YouTube, Tidal, Amazon, SoundCloud)" },
        { -15, "-15 LUFS  (Deezer)" },
        { -16, "-16 LUFS  (Apple Music)" },
        { -18, "-18 LUFS" },
        { -23, "-23 LUFS  (EBU R128 broadcast)" },
        { -24, "-24 LUFS  (ATSC A/85 US broadcast)" } };
    // tab order on screen
    const Page kPageOrder[] = { Page::Playback, Page::Spectrum, Page::Stereo, Page::StereoImage, Page::Correlation, Page::Phasing, Page::Lanes, Page::Dynamics, Page::Loudness, Page::Report };
    constexpr int kNumPages = 10;
    // the automatable Select page parameter keeps its original seven pages and order (Phasing and Report aren't automatable)
    const Page kParamOrder[] = { Page::Playback, Page::Spectrum, Page::Stereo, Page::StereoImage, Page::Correlation, Page::Dynamics, Page::Loudness };
    constexpr int kParamPages = 7;
    const float kImgRanges[] = { 1.0f, 0.75f, 0.5f, 0.36f, 0.25f };
    const float kEnvHolds[] = { 0.5f, 1.0f, 2.0f, 5.0f, 10.0f };
    const double kZoomLo[] = { 20, 30, 50, 100, 200, 500, 1000 };
    const double kZoomHi[] = { 20000, 16000, 10000, 5000, 2000, 1000, 500 };
    const double kHistWindows[] = { 0, 10, 30, 60, 180, 600 };
    const float kTops[] = { 0, 6, 12, 24, 36 };
    const float kPsrTargets[] = { 5, 6, 7, 8, 10, 12, 14 };
    const float kNudges[] = { -50, -40, -30, -20, -10, -5, 0, 5, 10, 20, 30, 40, 50 };
}

RefDeckEditor::RefDeckEditor (RefDeckProcessor& p) : AudioProcessorEditor (p), proc (p)
{
    setLookAndFeel (&lnf);
    setOpaque (true);   // paint() fills the whole editor; avoids macOS compositing artefacts
    setWantsKeyboardFocus (true);

    // ---- A / B ----
    for (auto* b : { &aBtn, &bBtn })
    {
        b->setClickingTogglesState (false);
        addAndMakeVisible (b);
    }
    aBtn.setColour (juce::TextButton::buttonOnColourId, Theme::streamA);
    bBtn.setColour (juce::TextButton::buttonOnColourId, Theme::streamB);
    aBtn.setTooltip ("Listen to your mix (Tab toggles A/B)");
    bBtn.setTooltip ("Listen to the selected reference (Tab toggles A/B)");
    aBtn.onClick = [this] { proc.setMonitorB (false); updateABButtons(); };
    bBtn.onClick = [this] { proc.setMonitorB (true); updateABButtons(); };

    prevBtn.setTooltip ("Previous reference (Up arrow)");
    nextBtn.setTooltip ("Next reference (Down arrow)");
    prevBtn.onClick = [this] { proc.selectTrack (juce::jmax (0, proc.getSelectedIndex() - 1)); };
    nextBtn.onClick = [this] { proc.selectTrack (juce::jmin (proc.getNumTracks() - 1, proc.getSelectedIndex() + 1)); };

    modeBox.addItemList ({ "Sync", "Latch", "Cue", "Manual" }, 1);
    modeBox.setTooltip ("Sync: follows Ableton's timeline.  Latch: plays with Ableton and continues where it left off.  "
                        "Cue: restarts from the cue point on every play / switch to B.  Manual: RefDeck's own Play button.");
    modeAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (p.apvts, ParamIDs::playMode, modeBox);
    modeBox.onChange = [this] { updateModeControls(); };
    playBtn.setClickingTogglesState (true);
    playBtn.setColour (juce::TextButton::buttonOnColourId, Theme::loop.withAlpha (0.6f));
    playAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (p.apvts, ParamIDs::manualPlay, playBtn);
    rewindBtn.setTooltip ("Manual mode: back to the active cue");
    rewindBtn.onClick = [this] { if (auto t = proc.getTrack (proc.getSelectedIndex())) proc.requestSeek (t->cueSec.load()); };
    addChildComponent (rewindBtn);
    syncHereBtn.setTooltip ("Line the reference's cue point up with Ableton's current position");
    syncHereBtn.onClick = [this] { proc.setSyncStartHere(); };

    matchModeBox.addItemList ({ "To A (your mix)", "To B (selected ref)", "To target", "To quietest" }, 1);
    matchModeBox.setTooltip ("What Match levels everything to: your mix, the selected reference, the target LUFS (Settings), or the quietest track");
    updateMatchModeLabels();
    matchModeBox.setSelectedItemIndex (proc.matchMode.load(), juce::dontSendNotification);
    matchModeBox.onChange = [this] { proc.matchMode.store (matchModeBox.getSelectedItemIndex()); };
    matchBtn.setTooltip ("Level-match your mix and every reference by integrated loudness (play your mix for a while first)");
    matchBtn.onClick = [this] { doMatch(); };
    matchBtn.setButtonText ("Match");
    matchOnBtn.setClickingTogglesState (true);
    matchOnBtn.setColour (juce::TextButton::buttonOnColourId, Theme::loop.withAlpha (0.55f));
    matchOnBtn.setTooltip ("ON: Match levels your mix and every reference.  OFF: Match only levels the selected reference (and your mix)");
    matchOnAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (p.apvts, ParamIDs::matchAll, matchOnBtn);
    addAndMakeVisible (matchOnBtn);
    clearMatchBtn.onClick = [this] { proc.clearMatch(); matchMessage.clear(); };
    resetMetersBtn.setTooltip ("Reset the loudness meters (integrated, true peak) and history");
    resetMetersBtn.onClick = [this]
    {
        for (auto* m : { &proc.meterA, &proc.meterB, &proc.meterAF, &proc.meterBF }) m->requestReset();
        analyserView.resetHistory(); analyser.resetHistory(); analyser.resetSpectrum();
    };
    settingsBtn.onClick = [this] { showSettingsMenu(); };
    compactBtn.onClick = [this] { setCompact (! compact); };
    matchInfo.setFont (Theme::font (12.0f));
    matchInfo.setColour (juce::Label::textColourId, Theme::textDim);

    for (auto* c : std::initializer_list<juce::Component*> { &prevBtn, &nextBtn, &modeBox, &playBtn, &syncHereBtn, &matchModeBox, &matchBtn,
                                                              &clearMatchBtn, &resetMetersBtn, &settingsBtn, &compactBtn, &matchInfo })
        addAndMakeVisible (c);

    // ---- analysis header ----
    const char* pageNames[] = { "Playback", "Spectrum", "Stereo", "Stereo Image", "Stereo Corr.", "Phasing", "Lanes", "Dynamics", "Loudness", "Report" };
    for (int i = 0; i < kNumPages; ++i)
    {
        auto* b = pageBtns.add (new juce::TextButton (pageNames[i]));
        b->setColour (juce::TextButton::buttonOnColourId, Theme::panelHi.brighter (0.35f));
        const Page pg = kPageOrder[i];
        b->onClick = [this, pg] { setPage (pg); saveUiState(); };
        addAndMakeVisible (b);
    }
    pageBtns[0]->setTooltip ("Big stereo waveform, file details, monitor modes, named filter bands and the sync start position");
    pageBtns[2]->setTooltip ("Stereo width per band: how much of each band is side (L-R) signal");
    pageBtns[3]->setTooltip ("Where each frequency sits between left and right (line) and how wide it spreads (shape). Frequency runs bottom to top");
    pageBtns[4]->setTooltip ("Stereo correlation per band (left against right of the whole mix): +1 mono-compatible, 0 wide, below 0 a stereo sound out of phase with itself");
    pageBtns[5]->setTooltip ("Phasing between tracks: which tracks cancel each other, double the same sound or stack up their peaks (needs RefDeck Send on the tracks)");
    pageBtns[6]->setTooltip ("Track lanes: the whole song's loudness, peaks and PSR for the master and chosen tracks (RefDeck Send), on one bar ruler");
    pageBtns[7]->setTooltip ("Dynamics per band: peak-to-average level over the last 3 s");
    pageBtns[9]->setTooltip ("Mix report: compares your mix with the references on every measure and recommends what to change. Save as PDF or Word");

    imgRangeBox.addItemList ({ "100%", "75%", "50%", "36%", "25%" }, 1);
    imgRangeBox.setTooltip ("Range (horizontal zoom): a smaller range magnifies small left/right differences");
    imgRangeBox.onChange = [this] { analyserView.imageRange = kImgRanges[juce::jmax (0, imgRangeBox.getSelectedItemIndex())]; saveUiState(); };
    envHoldBox.addItemList ({ "Hold 0.5s", "Hold 1s", "Hold 2s", "Hold 5s", "Hold 10s" }, 1);
    envHoldBox.setTooltip ("How long the faint outer shape holds the widest recent spread");
    envHoldBox.onChange = [this] { analyser.setEnvelopeHoldSeconds (kEnvHolds[juce::jmax (0, envHoldBox.getSelectedItemIndex())]); saveUiState(); };
    auto shortHz = [] (double f) { return f >= 1000 ? juce::String (f / 1000.0, f >= 10000 || std::fmod (f, 1000.0) < 1 ? 0 : 1) + "k" : juce::String ((int) f); };
    for (double f : kZoomLo) zoomLoBox.addItem ("Lo " + shortHz (f), zoomLoBox.getNumItems() + 1);
    for (double f : kZoomHi) zoomHiBox.addItem ("Hi " + shortHz (f), zoomHiBox.getNumItems() + 1);
    zoomLoBox.setTooltip ("Zoom: lowest frequency shown");
    zoomHiBox.setTooltip ("Zoom: highest frequency shown");
    auto applyZoom = [this]
    {
        double lo = kZoomLo[juce::jmax (0, zoomLoBox.getSelectedItemIndex())], hi = kZoomHi[juce::jmax (0, zoomHiBox.getSelectedItemIndex())];
        if (hi <= lo * 2.0) hi = lo * 2.0; // keep at least an octave on screen
        analyserView.zoomLoHz = lo; analyserView.zoomHiHz = hi;
        saveUiState();
    };
    zoomLoBox.onChange = applyZoom;
    zoomHiBox.onChange = applyZoom;
    for (auto* c : std::initializer_list<juce::Component*> { &imgRangeBox, &envHoldBox, &zoomLoBox, &zoomHiBox }) addChildComponent (c);

    corrViewBox.addItemList ({ "Meters", "History" }, 1);
    corrViewBox.setTooltip ("Meters: correlation across frequency.  History: full-band correlation over time");
    corrViewBox.onChange = [this] { analyserView.corrHistory = corrViewBox.getSelectedItemIndex() == 1; setPage (page); saveUiState(); };
    histWindowBox.addItemList ({ "Fit all", "10 s", "30 s", "1 min", "3 min", "10 min" }, 1);
    histWindowBox.setTooltip ("History window. Fit all shows everything since the last reset (up to 10 minutes)");
    histWindowBox.onChange = [this]
    {
        const double w = kHistWindows[juce::jmax (0, histWindowBox.getSelectedItemIndex())];
        analyserView.historySeconds = w; analyserView.psrHistSeconds = w; analyserView.loudHistSeconds = w;
        saveUiState();
    };
    corrRangeBtn.setClickingTogglesState (true);
    corrRangeBtn.setToggleState (true, juce::dontSendNotification);
    corrRangeBtn.setColour (juce::TextButton::buttonOnColourId, Theme::panelHi.brighter (0.35f));
    corrRangeBtn.setTooltip ("Show the held lowest/highest correlation per band (red below 0 = out of phase moments)");
    corrRangeBtn.onClick = [this] { analyserView.corrShowRange = corrRangeBtn.getToggleState(); saveUiState(); };
    for (auto* c : std::initializer_list<juce::Component*> { &corrViewBox, &histWindowBox, &corrRangeBtn }) addChildComponent (c);

    styleBox.addItemList ({ "Plot", "Octave", "1/3 octave", "Critical", "Multi-band" }, 1);
    styleBox.onChange = [this]
    {
        if (page != Page::Loudness && page != Page::Playback) pageStyle[(int) page] = styleBox.getSelectedItemIndex();
        analyser.setStyle ((refdeck::GraphStyle) styleBox.getSelectedItemIndex());
        weightBox.setEnabled (styleBox.getSelectedItemIndex() == 0);
        saveUiState();
    };
    layoutBox.addItemList ({ "Single", "Dual", "Layered" }, 1);
    layoutBox.setTooltip ("Single: the stream you are hearing.  Dual: A and B side by side.  Layered: A over B");
    styleBox.setTooltip ("Graph style");
    layoutBox.onChange = [this]
    {
        analyserView.layout = (Layout) layoutBox.getSelectedItemIndex();
        if (! loadingUi) pageLayout[(int) page] = layoutBox.getSelectedItemIndex();
        saveUiState();
    };
    rangeBox.addItemList ({ "36 dB", "48 dB", "60 dB", "90 dB" }, 1);
    rangeBox.setTooltip ("Spectrum display range");
    rangeBox.onChange = [this] { const float r[] = { 36, 48, 60, 90 }; analyserView.rangeDb = r[juce::jmax (0, rangeBox.getSelectedItemIndex())]; saveUiState(); };
    holdBox.addItemList ({ "Avg 0.1s", "Avg 0.3s", "Avg 0.6s", "Avg 1s", "Avg 2s", "Avg 5s", "Avg 10s", juce::String (juce::CharPointer_UTF8 ("Avg \xe2\x88\x9e")) }, 1);
    holdBox.onChange = [this]
    {
        const float h[] = { 0.1f, 0.3f, 0.6f, 1, 2, 5, 10, 0 };   // 0 = Infinite (whole-song average on the spectrum)
        const bool wasInfinite = analyser.isAverageInfinite();
        analyser.setHoldSeconds (h[juce::jmax (0, holdBox.getSelectedItemIndex())]);
        if (wasInfinite != analyser.isAverageInfinite()) analyser.resetSpectrum();
        saveUiState();
    };
    holdBox.setTooltip ("Meter hold / averaging time");
    weightBox.addItemList ({ "Tilt 0", "Tilt +3", "Tilt +4.5" }, 1);
    weightBox.setTooltip ("FFT weighting (tilt) for the Plot style; +3 dB/oct makes pink noise look flat");
    weightBox.onChange = [this] { const float w[] = { 0, 3, 4.5f }; analyser.setWeighting (w[juce::jmax (0, weightBox.getSelectedItemIndex())]); saveUiState(); };
    showABtn.setClickingTogglesState (true); showBBtn.setClickingTogglesState (true);
    showABtn.setColour (juce::TextButton::buttonOnColourId, Theme::streamA.withAlpha (0.7f));
    showBBtn.setColour (juce::TextButton::buttonOnColourId, Theme::streamB.withAlpha (0.7f));
    showABtn.setTooltip ("Show your mix on the graphs"); showBBtn.setTooltip ("Show the reference on the graphs");
    showABtn.onClick = [this] { analyserView.showA = showABtn.getToggleState(); saveUiState(); };
    showBBtn.onClick = [this] { analyserView.showB = showBBtn.getToggleState(); saveUiState(); };
    for (auto* c : std::initializer_list<juce::Component*> { &styleBox, &layoutBox, &rangeBox, &holdBox, &weightBox, &showABtn, &showBBtn })
        addAndMakeVisible (c);

    // ---- spectrum lines, zoom menu, freeze / latch ----
    topBox.addItemList ({ "0", "+6", "+12", "+24", "+36" }, 1);
    topBox.onChange = [this] { analyserView.topDb = kTops[juce::jmax (0, topBox.getSelectedItemIndex())]; saveUiState(); };
    linesBtn.setTooltip ("Spectrum lines: Peak (fast), Hold (held peaks) and Average (set the time, or Infinite for the whole song)");
    linesBtn.onClick = [this] { showLinesMenu(); };
    zoomBtn.setTooltip ("Zoom: frequency range, link it to the listening filter, and the spectrum's dB range");
    zoomBtn.onClick = [this] { showZoomMenu(); };
    for (auto* b : { &freezeBtn, &latchBtn, &postFilterBtn, &autoScaleBtn, &histIBtn, &histSBtn, &histMBtn })
    {
        b->setClickingTogglesState (true);
        b->setColour (juce::TextButton::buttonOnColourId, Theme::panelHi.brighter (0.35f));
    }
    freezeBtn.setColour (juce::TextButton::buttonOnColourId, Theme::cue.withAlpha (0.6f));
    freezeBtn.setTooltip ("Pause the graphs and histories (the audio keeps playing)");
    latchBtn.setTooltip ("Latch to Ableton's transport: graphs and histories pause while Ableton is stopped");
    freezeBtn.onClick = [this] { saveUiState(); };
    latchBtn.onClick = [this] { saveUiState(); };
    dynViewBox.addItemList ({ "PSR", "Per band" }, 1);
    dynViewBox.setTooltip ("PSR: dynamics over time against a target.  Per band: peak-to-average per frequency band");
    dynViewBox.onChange = [this] { analyserView.dynBands = dynViewBox.getSelectedItemIndex() == 1; setPage (page); saveUiState(); };
    for (float t : kPsrTargets)
        psrTargetBox.addItem ("Target " + juce::String (juce::roundToInt (t)), psrTargetBox.getNumItems() + 1);
    psrTargetBox.setTooltip ("Dynamics target. 12-14 suits a mix-down, 7-8 a loud master that keeps its punch, 5-6 a dense club master");
    psrTargetBox.onChange = [this] { analyserView.psrTarget = kPsrTargets[juce::jmax (0, psrTargetBox.getSelectedItemIndex())]; saveUiState(); };
    postFilterBtn.setTooltip ("Measure the dynamics of just the listening filter's band (e.g. the bass)");
    postFilterBtn.onClick = [this] { analyserView.postFilter = postFilterBtn.getToggleState(); proc.postFilterMeters.store (postFilterBtn.getToggleState());
                                     analyserView.resetHistory(); saveUiState(); };
    autoScaleBtn.setTooltip ("Fit the history graph's vertical scale to the measurements");
    autoScaleBtn.onClick = [this] { analyserView.autoScale = autoScaleBtn.getToggleState(); saveUiState(); };
    histIBtn.setTooltip ("Show integrated loudness in the history");
    histSBtn.setTooltip ("Show short-term loudness in the history");
    histMBtn.setTooltip ("Show momentary loudness in the history");
    histIBtn.onClick = [this] { analyserView.histI = histIBtn.getToggleState(); saveUiState(); };
    histSBtn.onClick = [this] { analyserView.histS = histSBtn.getToggleState(); saveUiState(); };
    histMBtn.onClick = [this] { analyserView.histM = histMBtn.getToggleState(); saveUiState(); };
    for (int i = 0; i < (int) std::size (kTargets); ++i) loudTargetBox.addItem ("Target " + juce::String (juce::roundToInt (kTargets[i].lufs)) + " LUFS", i + 1);
    loudTargetBox.setTooltip ("Loudness target: meters and history turn red above it");
    loudTargetBox.onChange = [this]
    {
        const int i = loudTargetBox.getSelectedItemIndex();
        if (i >= 0) { proc.targetLufs.store (kTargets[i].lufs); updateMatchModeLabels(); }
    };
    for (auto* c : std::initializer_list<juce::Component*> { &linesBtn, &zoomBtn, &freezeBtn, &latchBtn, &dynViewBox, &psrTargetBox, &loudTargetBox,
                                                              &postFilterBtn, &autoScaleBtn, &histIBtn, &histSBtn, &histMBtn })
        addChildComponent (c);

    // ---- main panels ----
    for (auto* c : std::initializer_list<juce::Component*> { &analyserView, &trackList, &waveform, &meters, &filterBar, &loopBtn, &cueBtns })
        addAndMakeVisible (c);
    addChildComponent (playbackView);
    addChildComponent (reportView);
    addChildComponent (phasingView);
    addChildComponent (lanesView);
    addChildComponent (sourcesPanel);
    addChildComponent (sourcesBtn);
    sourcesBtn.setClickingTogglesState (true);
    sourcesBtn.setColour (juce::TextButton::buttonOnColourId, Theme::loop.withAlpha (0.55f));
    sourcesBtn.setTooltip ("Sources: which tracks in your Live set fill a frequency range (Sub, Mid bass, ... Air, or Cmd-drag the graph). Needs RefDeck Sends on the tracks");
    sourcesBtn.onClick = [this] { setSources (sourcesBtn.getToggleState()); saveUiState(); };
    analyserView.onSourcesRange = [this] (double lo, double hi) { sourcesPanel.setRange (lo, hi, -1); };
    sourcesPanel.onChange = [this] { saveUiState(); };
    reportView.getPsrTarget = [this] { return kPsrTargets[juce::jmax (0, psrTargetBox.getSelectedItemIndex())]; };
    playbackView.onFilterHold = [this] { filterBar.setHold (true); };
    matchInfo.toFront (false);
    loopBtn.setClickingTogglesState (true);
    loopBtn.setColour (juce::TextButton::buttonOnColourId, Theme::loop.withAlpha (0.6f));
    loopBtn.setTooltip ("Loop on/off. With no loop yet, starts a 4-bar loop at the playhead. Shift-drag on the waveform draws one; "
                        "drag its green bar to move it, its edges to resize; right-click the waveform for loop tools");
    loopBtn.onClick = [this] { if (auto t = proc.getTrack (proc.getSelectedIndex())) loopOnOrCreate (proc, *t, loopBtn.getToggleState()); waveform.repaint(); };
    cueBtns.onChange = [this] { waveform.repaint(); };
    for (auto* f : { &compactFaderA, &compactFaderB })
    {
        f->setSliderStyle (juce::Slider::LinearBar);
        f->setTextValueSuffix (" dB");
        f->setDoubleClickReturnValue (true, 0.0);
        f->setColour (juce::Slider::backgroundColourId, Theme::bg);
        addChildComponent (f);
    }
    compactFaderA.setColour (juce::Slider::trackColourId, Theme::streamA.withAlpha (0.45f));
    compactFaderB.setColour (juce::Slider::trackColourId, Theme::streamB.withAlpha (0.45f));
    compactFaderA.setTooltip ("A level"); compactFaderB.setTooltip ("B level");
    compactAttA = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (p.apvts, ParamIDs::levelA, compactFaderA);
    compactAttB = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (p.apvts, ParamIDs::levelB, compactFaderB);
    addChildComponent (compactCues);
    addChildComponent (missingPanel);
    addChildComponent (alignPanel);
    missingPanel.onClose = [this] { trackList.refresh(); };
    trackList.onLocateMissing = [this] { missingPanel.setBounds (getLocalBounds()); missingPanel.open(); };
    trackList.onReplace = [this] (int row) { chooseReplacement (row); };
    waveform.onChange = [this] { if (auto t = proc.getTrack (proc.getSelectedIndex())) loopBtn.setToggleState (t->loopOn.load(), juce::dontSendNotification); };

    // ---- compact ----
    compactTrackBox.onChange = [this] { if (compactTrackBox.getSelectedItemIndex() >= 0) proc.selectTrack (compactTrackBox.getSelectedItemIndex()); };
    compactReadout.setFont (Theme::font (13.0f, true));
    compactReadout.setJustificationType (juce::Justification::centred);
    addChildComponent (compactTrackBox);
    addChildComponent (compactReadout);

    loadUiState();
    // window size and compact view are host parameters too (automation); the saved UI state wins on open
    setParamPlain (proc.apvts, ParamIDs::uiSize, (float) uiSize);
    setParamPlain (proc.apvts, ParamIDs::compactMode, compact ? 1.0f : 0.0f);
    lastSizeParam = uiSize; lastCompactParam = compact ? 1 : 0;
    shownMissingGen = proc.missingGeneration.load() - 1;   // offer to relink anything missing right away
    proc.addChangeListener (this);
    trackList.refresh();
    updateModeControls();
    updateABButtons();

    setResizable (true, true);
    setResizeLimits (kCompactSize.x, kCompactSize.y, 2200, 1400);
    if (compact) setSize (kCompactSize.x, kCompactSize.y);
    else setSize (kSizes[uiSize].x, kSizes[uiSize].y);
    setCompact (compact);
    startTimerHz (30);
}

RefDeckEditor::~RefDeckEditor()
{
    stopTimer();
    proc.phaseEngine.sourcesActive.store (false);   // nobody is looking: stop the per-track spectra
    proc.removeChangeListener (this);
    saveUiState();
    proc.editorClosing();
    setLookAndFeel (nullptr);
}

// ---------------------------------------------------------------------------------------------------------------
void RefDeckEditor::paint (juce::Graphics& g)
{
    g.fillAll (Theme::bg);
    if (compact) return;
    if (! showLogo) return;
    g.setColour (Theme::text); g.setFont (Theme::font (20.0f, true));
    g.drawText ("RefDeck", topBar.withWidth (110).withTrimmedLeft (12), juce::Justification::centredLeft);
}

void RefDeckEditor::paintOverChildren (juce::Graphics& g)
{
    if (! dragHover) return;
    g.setColour (Theme::streamB.withAlpha (0.12f));
    g.fillRect (getLocalBounds());
    g.setColour (Theme::streamB);
    g.drawRect (getLocalBounds(), 3);
    g.setFont (Theme::font (20.0f, true));
    g.drawText ("Drop to add reference tracks", getLocalBounds(), juce::Justification::centred);
}

void RefDeckEditor::resized()
{
    missingPanel.setBounds (getLocalBounds());
    alignPanel.setBounds (getLocalBounds());
    auto r = getLocalBounds();
    if (compact)
    {
        r = r.reduced (8);
        auto row3 = r.removeFromBottom (r.getHeight() / 3).reduced (0, 2);
        compactCues.setBounds (row3.removeFromLeft (150)); row3.removeFromLeft (10);
        compactFaderA.setBounds (row3.removeFromLeft (row3.getWidth() / 2 - 4)); row3.removeFromLeft (8);
        compactFaderB.setBounds (row3);
        auto row = r.removeFromTop (r.getHeight() / 2).reduced (0, 2);
        aBtn.setBounds (row.removeFromLeft (56)); row.removeFromLeft (4);
        bBtn.setBounds (row.removeFromLeft (56)); row.removeFromLeft (8);
        prevBtn.setBounds (row.removeFromLeft (26)); row.removeFromLeft (2);
        nextBtn.setBounds (row.removeFromLeft (26)); row.removeFromLeft (6);
        compactBtn.setBounds (row.removeFromRight (84));
        row.removeFromRight (6);
        compactTrackBox.setBounds (row);
        auto row2 = r.reduced (0, 2);
        matchModeBox.setBounds (row2.removeFromLeft (190)); row2.removeFromLeft (4);
        matchBtn.setBounds (row2.removeFromLeft (70)); row2.removeFromLeft (4);
        matchOnBtn.setBounds (row2.removeFromLeft (96)); row2.removeFromLeft (4);
        clearMatchBtn.setBounds (row2.removeFromLeft (52)); row2.removeFromLeft (6);
        compactReadout.setBounds (row2);
        return;
    }

    const float scale = juce::jlimit (0.85f, 1.4f, getHeight() / 720.0f);
    const int bh = (int) (30 * scale);

    topBar = r.removeFromTop (bh + 16);
    {
        auto t = topBar.reduced (8, 8);
        showLogo = getWidth() >= 1100;
        if (showLogo) t.removeFromLeft (104);
        aBtn.setBounds (t.removeFromLeft (bh + 22)); t.removeFromLeft (4);
        bBtn.setBounds (t.removeFromLeft (bh + 22)); t.removeFromLeft (6);
        prevBtn.setBounds (t.removeFromLeft (bh - 4)); t.removeFromLeft (2);
        nextBtn.setBounds (t.removeFromLeft (bh - 4)); t.removeFromLeft (12);
        modeBox.setBounds (t.removeFromLeft (88)); t.removeFromLeft (4);
        playBtn.setBounds (t.removeFromLeft (60));
        syncHereBtn.setBounds (playBtn.getBounds().withWidth (80));
        if (rewindBtn.isVisible()) { t.removeFromLeft (4); rewindBtn.setBounds (t.removeFromLeft (64)); }
        t.removeFromLeft (playBtn.isVisible() ? 0 : 20);
        t.removeFromLeft (10);
        compactBtn.setBounds (t.removeFromRight (76)); t.removeFromRight (4);
        settingsBtn.setBounds (t.removeFromRight (76)); t.removeFromRight (8);
        resetMetersBtn.setBounds (t.removeFromRight (getWidth() < 1100 ? 64 : 104)); t.removeFromRight (8);
        resetMetersBtn.setButtonText (getWidth() < 1100 ? "Reset" : "Reset meters");
        // match group: [mode] [Match] [Match ON/OFF] [Clear]
        clearMatchBtn.setBounds (t.removeFromRight (52)); t.removeFromRight (4);
        matchOnBtn.setBounds (t.removeFromRight (96)); t.removeFromRight (4);
        matchBtn.setBounds (t.removeFromRight (70)); t.removeFromRight (4);
        matchModeBox.setBounds (t.withWidth (juce::jlimit (110, 230, t.getWidth())));
        matchInfo.setBounds (trackList.getBounds().getX(), 0, 0, 0);
    }

    r = r.reduced (8, 0).withTrimmedBottom (8);
    auto left = r.removeFromLeft (juce::jlimit (220, 330, getWidth() / 4));
    trackList.setBounds (left);
    matchInfo.setBounds (left.getX() + 6, left.getY() + 22, left.getWidth() - 12, 18);
    r.removeFromLeft (8);
    auto right = r.removeFromRight (juce::jlimit (150, 190, getWidth() / 8));
    meters.setBounds (right);
    r.removeFromRight (8);

    filterBar.setBounds (r.removeFromBottom ((int) (38 * scale)));
    r.removeFromBottom (6);
    bottomStrip = r.removeFromBottom ((int) (74 * scale));
    {
        auto b = bottomStrip;
        auto btns = b.removeFromRight (96);
        loopBtn.setBounds (btns.removeFromTop (btns.getHeight() / 2).reduced (4, 2));
        cueBtns.setBounds (btns.reduced (4, 4));
        waveform.setBounds (b);
    }
    r.removeFromBottom (6);

    analysisHeader = r.removeFromTop ((int) (26 * scale) * 2 + 4);
    {
        auto h = analysisHeader;
        auto row1 = h.removeFromTop (h.getHeight() / 2 - 2);
        h.removeFromTop (4);
        const int pw = juce::jmin (110, row1.getWidth() / pageBtns.size());
        for (auto* b : pageBtns) { b->setBounds (row1.removeFromLeft (pw - 2)); row1.removeFromLeft (2); }
        auto row2 = h;
        showBBtn.setBounds (row2.removeFromRight (34)); row2.removeFromRight (2);
        showABtn.setBounds (row2.removeFromRight (34)); row2.removeFromRight (8);
        // lay out whichever option boxes this page shows, left to right
        juce::Array<juce::Component*> boxes;
        for (auto* c : std::initializer_list<juce::Component*> { &corrViewBox, &dynViewBox, &histIBtn, &histSBtn, &histMBtn, &styleBox, &layoutBox, &linesBtn, &sourcesBtn,
                                                                 &imgRangeBox, &corrRangeBtn, &holdBox, &envHoldBox, &psrTargetBox, &loudTargetBox,
                                                                 &postFilterBtn, &histWindowBox, &autoScaleBtn, &weightBox, &zoomBtn, &freezeBtn, &latchBtn })
            if (c->isVisible()) boxes.add (c);
        // buttons get a little less room than drop-downs
        float units = 0;
        for (auto* c : boxes) units += dynamic_cast<juce::ComboBox*> (c) != nullptr ? 1.25f : 0.8f;
        const float unit = units > 0 ? juce::jmin (100.0f, (float) row2.getWidth() / units) : 0.0f;
        for (auto* c : boxes) c->setBounds (row2.removeFromLeft ((int) (unit * (dynamic_cast<juce::ComboBox*> (c) != nullptr ? 1.25f : 0.8f))).reduced (1, 0));
    }
    r.removeFromTop (4);
    if (sourcesPanel.isVisible())
    {
        auto side = r.removeFromRight (juce::jlimit (260, 380, (int) (r.getWidth() * 0.32f)));
        r.removeFromRight (6);
        sourcesPanel.scale = juce::jlimit (0.9f, 1.25f, scale);
        sourcesPanel.setBounds (side);
    }
    analyserView.setBounds (r);

    // the Playback page takes the graph, options row and waveform strip
    const int top = pageBtns[0]->getBottom() + 4;
    playbackView.setBounds (r.getX(), top, r.getWidth(), bottomStrip.getBottom() - top);
    reportView.setBounds (r.getX(), top, r.getWidth(), bottomStrip.getBottom() - top);
    reportView.setScale (juce::jlimit (0.9f, 1.25f, scale));
    phasingView.setBounds (reportView.getBounds());
    phasingView.setScale (juce::jlimit (0.9f, 1.25f, scale));
    lanesView.setBounds (reportView.getBounds());
    lanesView.setScale (juce::jlimit (0.9f, 1.25f, scale));
}

// ---------------------------------------------------------------------------------------------------------------
void RefDeckEditor::timerCallback()
{
    const bool manualPlaying = proc.apvts.getRawParameterValue (ParamIDs::playMode)->load() > 2.5f
                               && proc.apvts.getRawParameterValue (ParamIDs::manualPlay)->load() > 0.5f;
    latchedPause = latchBtn.getToggleState() && ! proc.isHostPlaying() && ! manualPlaying;
    const bool paused = freezeBtn.getToggleState() || latchedPause;
    analyserView.frozen = paused;
    if (paused) analyser.drain (proc);
    else
    {
        analyser.update (proc, 1.0 / 30.0);
        analyserView.tick();   // histories keep recording whichever page is showing
    }
    if (! compact)
    {
        if (page == Page::Playback) playbackView.tick();
        else if (page == Page::Report) { if (++reportTick % 8 == 0) reportView.tick(); }
        else if (page == Page::Phasing) { if (++reportTick % 15 == 0) phasingView.tick(); }
        else if (page == Page::Lanes) { if (++reportTick % 3 == 0) lanesView.tick(); }
        else if (paused) analyserView.repaint();
        if (sourcesPanel.isVisible()) sourcesPanel.tick();
        meters.tick();
        waveform.tick();
        cueBtns.repaint();
        filterBar.tick();
    }
    updateABButtons();
    matchOnBtn.setButtonText (proc.isMatchAll() ? "Match all: ON" : "Match all: OFF");
    if (std::abs (shownTarget - proc.targetLufs.load()) > 0.01f) updateMatchModeLabels();

    // host automation of the page, window size, compact view and filter zoom lock
    {
        const int pg = (int) proc.apvts.getRawParameterValue (ParamIDs::pageSelect)->load();
        if (pg != lastPageParam && pg >= 0 && pg < kParamPages) { lastPageParam = pg; if (kParamOrder[pg] != page) { setPage (kParamOrder[pg]); saveUiState(); } }
        const int cp = proc.apvts.getRawParameterValue (ParamIDs::compactMode)->load() > 0.5f ? 1 : 0;
        if (cp != lastCompactParam) { lastCompactParam = cp; if ((cp == 1) != compact) setCompact (cp == 1); }
        const int sz = (int) proc.apvts.getRawParameterValue (ParamIDs::uiSize)->load();
        if (sz != lastSizeParam) { lastSizeParam = sz; if (! compact && sz != uiSize) setUiSize (sz); }
        const bool link = proc.apvts.getRawParameterValue (ParamIDs::zoomLink)->load() > 0.5f;
        if (link != analyserView.zoomLink) { analyserView.zoomLink = link; setPage (page); }
    }
    // references that can't be found: offer the relink dialog once per session / set load
    if (proc.missingGeneration.load() != shownMissingGen)
    {
        bool anyLoading = false;
        for (auto& t : proc.getTracksSnapshot()) anyLoading = anyLoading || t->state.load() == RefTrack::Loading;
        if (! anyLoading)
        {
            shownMissingGen = proc.missingGeneration.load();
            if (proc.countMissing() > 0) { missingPanel.setBounds (getLocalBounds()); missingPanel.open(); }
        }
    }
    proc.syncParamsFromSelectedTrack();   // keep "Track gain" / "Select cue" / mode in step with edits made here
    if (! compact) compactCues.repaint(); else compactCues.repaint();

    const int n = proc.getNumTracks(), sel = proc.getSelectedIndex();
    if (sel != lastSelected && lastSelected >= -1 && proc.resetAnalysisOnTrackChange.load())
    {
        analyserView.resetHistory(); analyser.resetHistory(); analyser.resetSpectrum();
        proc.meterBF.requestReset();
    }
    if (n != lastNumTracks || sel != lastSelected)
    {
        lastNumTracks = n; lastSelected = sel;
        trackList.refresh();
        compactTrackBox.clear (juce::dontSendNotification);
        auto snap = proc.getTracksSnapshot();
        for (int i = 0; i < (int) snap.size(); ++i) compactTrackBox.addItem (juce::String (i + 1) + ". " + snap[(size_t) i]->name, i + 1);
        compactTrackBox.setSelectedItemIndex (sel, juce::dontSendNotification);
        if (auto t = proc.getTrack (sel)) loopBtn.setToggleState (t->loopOn.load(), juce::dontSendNotification);
    }

    // match summary
    {
        juce::String s;
        if (matchMessage.isNotEmpty()) s = matchMessage;
        else
        {
            const float ga = proc.getStoredMatchGainA();
            float gb = 0; if (auto t = proc.getTrack (sel)) gb = t->matchGainDb.load();
            if (std::abs (ga) > 0.01f || std::abs (gb) > 0.01f)
                s = "Matched:  A " + Theme::formatDb (ga) + " dB   B " + Theme::formatDb (gb) + " dB";
            else
                s = "Mix measured: " + Theme::formatLufs (proc.meterA.getIntegrated()) + " LUFS (" + Theme::formatTime (proc.meterA.getMeasuredSeconds()) + ")";
        }
        if (matchInfo.getText() != s) matchInfo.setText (s, juce::dontSendNotification);
    }

    if (compact)
    {
        const bool b = proc.isMonitoringB();
        const auto& m = b ? proc.meterB : proc.meterA;
        float g = proc.getMatchGainA();
        if (b) { g = 0; if (auto t = proc.getTrack (sel)) g = proc.getTrackMatch (*t); }
        const float st = m.shortTerm.load(), I = m.getIntegrated();
        compactReadout.setColour (juce::Label::textColourId, b ? Theme::streamB : Theme::streamA);
        compactReadout.setText ((b ? "B  " : "A  ") + juce::String ("S ") + Theme::formatLufs (st > -99 ? st + g : -100.0f)
                                    + "   I " + Theme::formatLufs (I > -99 ? I + g : -100.0f) + " LUFS", juce::dontSendNotification);
    }
}

void RefDeckEditor::changeListenerCallback (juce::ChangeBroadcaster*)
{
    trackList.refresh();
    lastNumTracks = -1; // rebuild compact list on next tick
}

void RefDeckEditor::filesDropped (const juce::StringArray& files, int x, int y)
{
    dragHover = false;
    // a single file dropped onto an existing reference: offer to replace it
    if (files.size() == 1 && ! compact && trackList.getBounds().contains (x, y) && juce::File (files[0]).existsAsFile())
    {
        const int row = trackList.rowAtEditorPoint (trackList.getLocalPoint (this, juce::Point<int> (x, y)));
        if (row >= 0) { askReplace (row, juce::File (files[0])); repaint(); return; }
    }
    juce::Array<juce::File> list;
    for (auto& f : files) list.add (juce::File (f));
    const bool wasEmpty = proc.getNumTracks() == 0;
    proc.addFiles (list);
    if (wasEmpty) proc.selectTrack (0);
    trackList.refresh();
    repaint();
}

bool RefDeckEditor::keyPressed (const juce::KeyPress& k)
{
    if (k == juce::KeyPress::tabKey) { proc.setMonitorB (! proc.isMonitoringB()); return true; }
    if (k == juce::KeyPress::upKey) { prevBtn.triggerClick(); return true; }
    if (k == juce::KeyPress::downKey) { nextBtn.triggerClick(); return true; }
    if (k.getTextCharacter() == 'a' || k.getTextCharacter() == 'A') { proc.setMonitorB (false); return true; }
    if (k.getTextCharacter() == 'b' || k.getTextCharacter() == 'B') { proc.setMonitorB (true); return true; }
    return false;
}

void RefDeckEditor::updateABButtons()
{
    const bool b = proc.isMonitoringB();
    aBtn.setToggleState (! b, juce::dontSendNotification);
    bBtn.setToggleState (b, juce::dontSendNotification);
}

void RefDeckEditor::updateModeControls()
{
    const int m = modeBox.getSelectedItemIndex();
    playBtn.setVisible (! compact && m == (int) PlayMode::Manual);
    rewindBtn.setVisible (! compact && m == (int) PlayMode::Manual);
    syncHereBtn.setVisible (! compact && m == (int) PlayMode::Sync);
    resized();
}

void RefDeckEditor::setPage (Page p)
{
    page = p;
    for (int i = 0; i < kParamPages; ++i)
        if (kParamOrder[i] == p && i != lastPageParam) { lastPageParam = i; setParamPlain (proc.apvts, ParamIDs::pageSelect, (float) i); }
    analyserView.page = p;
    for (int i = 0; i < pageBtns.size(); ++i) pageBtns[i]->setToggleState (kPageOrder[i] == p, juce::dontSendNotification);
    const bool pb = p == Page::Playback;
    const bool img = p == Page::StereoImage;
    const bool corr = p == Page::Correlation;
    const bool hist = corr && analyserView.corrHistory;
    const bool spec = p == Page::Spectrum, loud = p == Page::Loudness;
    const bool dyn = p == Page::Dynamics, psrView = dyn && ! analyserView.dynBands;
    const bool phs = p == Page::Phasing, lns = p == Page::Lanes;
    const bool rep = p == Page::Report || phs || lns;   // full-page views without the graph controls
    const bool freqPage = ! loud && ! pb && ! psrView && ! hist && ! rep;   // pages with a frequency axis
    const bool full = ! compact && ! rep;
    styleBox.setVisible (freqPage && full);
    layoutBox.setVisible (! loud && ! pb && full);
    linesBtn.setVisible (spec && full);
    sourcesBtn.setVisible (spec && full);
    sourcesPanel.setVisible (spec && full && sourcesBtn.getToggleState());
    analyserView.sourcesOn = spec && sourcesBtn.getToggleState();
    weightBox.setVisible ((spec || p == Page::Stereo || (dyn && ! psrView)) && full);
    rangeBox.setVisible (false);
    imgRangeBox.setVisible (img && full);
    envHoldBox.setVisible ((spec || img || (corr && ! hist)) && full);
    zoomBtn.setVisible (freqPage && full);
    corrViewBox.setVisible (corr && full);
    corrRangeBtn.setVisible (corr && ! hist && full);
    dynViewBox.setVisible (dyn && full);
    psrTargetBox.setVisible (psrView && full);
    postFilterBtn.setVisible (psrView && full);
    loudTargetBox.setVisible (loud && full);
    for (auto* b : { &histIBtn, &histSBtn, &histMBtn }) b->setVisible (loud && full);
    histWindowBox.setVisible ((hist || psrView || loud) && full);
    autoScaleBtn.setVisible ((psrView || loud) && full);
    for (auto* b : { &freezeBtn, &latchBtn }) b->setVisible (! pb && full);
    holdBox.setVisible (! pb && ! loud && ! psrView && full);
    holdBox.setTooltip (spec ? "Average time for the spectrum's Average line (Infinite = whole song since the last reset)"
                             : "Average: how smoothly the lines follow the music");
    layoutBox.setSelectedItemIndex (pageLayout[(int) p], juce::dontSendNotification);
    analyserView.layout = (Layout) pageLayout[(int) p];
    zoomBtn.setButtonText (analyserView.zoomLink ? "Zoom: filter" : (std::abs (analyserView.zoomLoHz - 20.0) < 1 && std::abs (analyserView.zoomHiHz - 20000.0) < 1 ? "Zoom" : "Zoom *"));
    for (auto* c : std::initializer_list<juce::Component*> { &analyserView, &waveform, &loopBtn, &cueBtns, &showABtn, &showBBtn })
        c->setVisible (! pb && ! rep && ! compact);
    playbackView.setVisible (pb && ! compact);
    reportView.setVisible (p == Page::Report && ! compact);
    phasingView.setVisible (phs && ! compact);
    lanesView.setVisible (lns && ! compact);
    if (lns) lanesView.tick();
    if (p == Page::Report) reportView.tick();
    if (phs) phasingView.tick();
    if (freqPage)
    {
        styleBox.setSelectedItemIndex (pageStyle[(int) p], juce::dontSendNotification);
        analyser.setStyle ((refdeck::GraphStyle) pageStyle[(int) p]);
        weightBox.setEnabled (pageStyle[(int) p] == 0);
    }
    analyserView.repaint();
    resized();
}

void RefDeckEditor::setSources (bool on)
{
    proc.phaseEngine.sourcesActive.store (on);
    if (on) sourcesPanel.refresh();
    setPage (page);   // shows / hides the panel and relays out the graph
}

void RefDeckEditor::updateMatchModeLabels()
{
    shownTarget = proc.targetLufs.load();
    matchModeBox.changeItemText (3, "To target (" + juce::String (juce::roundToInt (shownTarget)) + " LUFS)");
}

void RefDeckEditor::doMatch()
{
    proc.matchMode.store (matchModeBox.getSelectedItemIndex());
    if (proc.applyMatch()) { matchMessage.clear(); return; }
    const auto mode = (refdeck::MatchMode) matchModeBox.getSelectedItemIndex();
    if (! proc.meterA.hasIntegrated() && mode != refdeck::MatchMode::Target && mode != refdeck::MatchMode::Quietest)
        matchMessage = "Play your mix for a few seconds first so RefDeck can measure it";
    else
        matchMessage = "Load a reference track first";
    juce::Timer::callAfterDelay (4000, [safe = juce::Component::SafePointer<RefDeckEditor> (this)] { if (safe) safe->matchMessage.clear(); });
}

void RefDeckEditor::showSettingsMenu()
{
    juce::PopupMenu m;
    m.addItem (1, "Revert to A when the plugin window closes", true, proc.revertToAOnClose.load());
    juce::PopupMenu targets;
    for (int i = 0; i < (int) std::size (kTargets); ++i)
        targets.addItem (100 + i, kTargets[i].label, true, std::abs (proc.targetLufs.load() - kTargets[i].lufs) < 0.01f);
    targets.addSeparator();
    targets.addItem (150, "Custom target...");
    m.addSubMenu ("Target loudness (" + juce::String (proc.targetLufs.load(), 1).replace (".0", "") + " LUFS)", targets);
    m.addItem (5, "Reset analysis when switching reference", true, proc.resetAnalysisOnTrackChange.load());
    m.addSeparator();
    m.addSectionHeader ("Sync mode");
    m.addItem (2, "Set sync start to Ableton's current position (" + Theme::formatTime (proc.getHostTimeSec()) + ")");
    m.addItem (3, "Reset sync start to 0:00 (currently " + Theme::formatTime (proc.getSyncStart()) + ")");
    juce::PopupMenu nudge;
    for (int i = 0; i < (int) std::size (kNudges); ++i)
        nudge.addItem (200 + i, (kNudges[i] > 0 ? "+" : "") + juce::String (juce::roundToInt (kNudges[i])) + " ms", true, std::abs (proc.nudgeMs.load() - kNudges[i]) < 0.01f);
    nudge.addSeparator();
    nudge.addItem (220, "Align window (sample-accurate, find automatically)...");
    m.addSubMenu ("Sync offset / delay compensation (" + juce::String (proc.getNudgeSamples()) + " samples)", nudge);
    m.addItem (221, "Align window...");
    juce::PopupMenu gl;
    const float kGl[] = { 0, 10, 20, 30, 40, 50, 75, 100, 150 };
    for (int i = 0; i < (int) std::size (kGl); ++i)
        gl.addItem (230 + i, kGl[i] == 0 ? juce::String ("Off") : juce::String (juce::roundToInt (kGl[i])) + " ms", true, std::abs (proc.graphicsLatencyMs.load() - kGl[i]) < 0.01f);
    gl.addSeparator();
    gl.addItem (229, "Delays what you hear so it lines up with the graphs (Ableton compensates)", false, false);
    m.addSubMenu ("Graphics latency (" + (proc.graphicsLatencyMs.load() > 0 ? juce::String (juce::roundToInt (proc.graphicsLatencyMs.load())) + " ms" : juce::String ("off")) + ")", gl);
    m.addSeparator();
    {
        const auto mu = proc.getMemoryUse();
        auto mb = [] (juce::int64 b) { return juce::String (juce::roundToInt ((double) b / (1024.0 * 1024.0))) + " MB"; };
        juce::PopupMenu st;
        st.addItem (510, "Stream from disk (uses little memory)", true, proc.streamFromDisk.load());
        st.addItem (511, "Load into RAM", true, ! proc.streamFromDisk.load());
        st.addSeparator();
        st.addItem (512, "In RAM: " + juce::String (mu.inRam) + " tracks, " + mb (mu.ramBytes), false, false);
        st.addItem (513, "Streamed: " + juce::String (mu.streamed) + " tracks, " + mb (mu.streamedBytes) + " on disk", false, false);
        st.addItem (514, "Right-click a track to override it", false, false);
        m.addSubMenu (juce::String ("Reference storage (") + (proc.streamFromDisk.load() ? "disk" : "RAM") + ")", st);
    }
    juce::PopupMenu sizes;
    const char* sizeNames[] = { "S", "M", "L", "XL" };
    for (int i = 0; i < 4; ++i) sizes.addItem (300 + i, sizeNames[i], true, uiSize == i && ! compact);
    m.addSubMenu ("Window size", sizes);
    showAnalysisSettings (m);
    m.addSeparator();
    juce::PopupMenu defs;
    defs.addItem (500, "Save current settings as defaults for new instances");
    defs.addItem (501, "Reset defaults to factory", RefDeckProcessor::hasUserDefaults());
    m.addSubMenu (juce::String ("Defaults for new instances") + (RefDeckProcessor::hasUserDefaults() ? " (yours)" : " (factory)"), defs);
    m.addSeparator();
    m.addItem (4, "RefDeck " + juce::String (JucePlugin_VersionString), false, false);

    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&settingsBtn), [this] (int r)
    {
        if (r == 1) proc.revertToAOnClose.store (! proc.revertToAOnClose.load());
        if (r == 5) proc.resetAnalysisOnTrackChange.store (! proc.resetAnalysisOnTrackChange.load());
        if (r == 150) customTarget();
        if (r == 2) proc.setSyncStartHere();
        if (r == 3) proc.setSyncStart (0.0);
        if (r >= 100 && r < 100 + (int) std::size (kTargets))
        {
            proc.targetLufs.store (kTargets[r - 100].lufs);
            updateMatchModeLabels();
            // re-apply if already matching to the target, so the new target takes effect straight away
            if (matchModeBox.getSelectedItemIndex() == (int) refdeck::MatchMode::Target && std::abs (proc.getStoredMatchGainA()) > 0.001f) doMatch();
        }
        if (r >= 200 && r < 200 + (int) std::size (kNudges)) proc.nudgeMs.store (kNudges[r - 200]);
        if (r == 220 || r == 221) openAlignPanel();
        if (r >= 230 && r < 239) { const float kGl[] = { 0, 10, 20, 30, 40, 50, 75, 100, 150 }; proc.setGraphicsLatencyMs (kGl[r - 230]); }
        if (r >= 300 && r < 304) { if (compact) setCompact (false); setUiSize (r - 300); }
        if (r >= 400 && r <= 402) { analyser.setFftOrder (12 + (r - 400)); saveUiState(); }
        if (r == 410) editMultiBandEdges();
        if (r == 500) { saveUiState(); proc.saveUserDefaults();
                        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "RefDeck",
                            "New RefDeck instances will start with these settings: page, sync mode, match mode and target, filter slope/type/width, "
                            "meter zoom, window size, analysis options and layouts. Sessions you already saved keep their own settings."); }
        if (r == 501) RefDeckProcessor::clearUserDefaults();
        if (r == 510 || r == 511) proc.setStreamFromDisk (r == 510);
    });
}

void RefDeckEditor::openAlignPanel()
{
    if (compact) setCompact (false);
    alignPanel.setBounds (getLocalBounds());
    alignPanel.open();
}

void RefDeckEditor::setUiSize (int i)
{
    uiSize = juce::jlimit (0, 3, i);
    setParamPlain (proc.apvts, ParamIDs::uiSize, (float) uiSize);
    lastSizeParam = uiSize;
    setSize (kSizes[uiSize].x, kSizes[uiSize].y);
    saveUiState();
}

void RefDeckEditor::setCompact (bool c)
{
    compact = c;
    compactBtn.setButtonText (c ? "Expand" : "Compact");
    for (auto* comp : std::initializer_list<juce::Component*> { &trackList, &meters, &filterBar,
                                                                 &modeBox, &settingsBtn, &resetMetersBtn, &matchInfo })
        comp->setVisible (! c);
    for (auto* b : pageBtns) b->setVisible (! c);
    compactTrackBox.setVisible (c);
    compactReadout.setVisible (c);
    for (auto* comp : std::initializer_list<juce::Component*> { &compactCues, &compactFaderA, &compactFaderB }) comp->setVisible (c);
    if (! loadingUi) { setParamPlain (proc.apvts, ParamIDs::compactMode, c ? 1.0f : 0.0f); lastCompactParam = c ? 1 : 0; }
    setPage (page);
    updateModeControls();
    if (c) setSize (kCompactSize.x, kCompactSize.y);
    else if (getHeight() < 400) setSize (kSizes[uiSize].x, kSizes[uiSize].y);
    lastNumTracks = -1;
    saveUiState();
}

void RefDeckEditor::saveUiState()
{
    if (loadingUi) return;
    auto& u = proc.uiState;
    u.setProperty ("page", (int) page, nullptr);
    u.setProperty ("layout", layoutBox.getSelectedItemIndex(), nullptr);
    u.setProperty ("range", rangeBox.getSelectedItemIndex(), nullptr);
    u.setProperty ("hold", holdBox.getSelectedItemIndex(), nullptr);
    u.setProperty ("weight", weightBox.getSelectedItemIndex(), nullptr);
    u.setProperty ("showA", showABtn.getToggleState(), nullptr);
    u.setProperty ("showB", showBBtn.getToggleState(), nullptr);
    juce::StringArray st;
    for (int s : pageStyle) st.add (juce::String (s));
    u.setProperty ("styles", st.joinIntoString (","), nullptr);
    u.setProperty ("imgRange", imgRangeBox.getSelectedItemIndex(), nullptr);
    u.setProperty ("envHold", envHoldBox.getSelectedItemIndex(), nullptr);
    u.setProperty ("zoomLo", zoomLoBox.getSelectedItemIndex(), nullptr);
    u.setProperty ("zoomHi", zoomHiBox.getSelectedItemIndex(), nullptr);
    u.setProperty ("corrView", corrViewBox.getSelectedItemIndex(), nullptr);
    u.setProperty ("sources", sourcesBtn.getToggleState(), nullptr);
    u.setProperty ("sourcesPreset", sourcesPanel.presetIndex(), nullptr);
    {
        juce::StringArray l; for (int v : pageLayout) l.add (juce::String (v));
        u.setProperty ("layouts", l.joinIntoString (","), nullptr);
    }
    u.setProperty ("top", topBox.getSelectedItemIndex(), nullptr);
    u.setProperty ("lines", juce::String (analyserView.showPeak ? "P" : "") + (analyserView.showHold ? "H" : "") + (analyserView.showAvg ? "A" : ""), nullptr);
    u.setProperty ("zoomLink", analyserView.zoomLink, nullptr);
    u.setProperty ("freeze", freezeBtn.getToggleState(), nullptr);
    u.setProperty ("latch", latchBtn.getToggleState(), nullptr);
    u.setProperty ("dynView", dynViewBox.getSelectedItemIndex(), nullptr);
    u.setProperty ("psrTarget", psrTargetBox.getSelectedItemIndex(), nullptr);
    u.setProperty ("lanesPsrTarget", lanesView.psrTargetIndex(), nullptr);
    u.setProperty ("postFilter", postFilterBtn.getToggleState(), nullptr);
    u.setProperty ("autoScale", autoScaleBtn.getToggleState(), nullptr);
    u.setProperty ("histISM", juce::String (histIBtn.getToggleState() ? "I" : "") + (histSBtn.getToggleState() ? "S" : "") + (histMBtn.getToggleState() ? "M" : ""), nullptr);
    u.setProperty ("fftOrder", analyser.getFftOrder(), nullptr);
    {
        juce::StringArray e; for (double v : analyser.getMultiBandEdges()) e.add (juce::String (juce::roundToInt (v)));
        u.setProperty ("mbEdges", e.joinIntoString (","), nullptr);
    }
    u.setProperty ("histWindow", histWindowBox.getSelectedItemIndex(), nullptr);
    u.setProperty ("corrRange", corrRangeBtn.getToggleState(), nullptr);
    u.setProperty ("uiSize", uiSize, nullptr);
    u.setProperty ("compact", compact, nullptr);
}

void RefDeckEditor::loadUiState()
{
    const juce::ScopedValueSetter<bool> svs (loadingUi, true);
    auto& u = proc.uiState;
    auto styles = juce::StringArray::fromTokens (u.getProperty ("styles", "0,2,1,4").toString(), ",", "");
    for (int i = 0; i < 7 && i < styles.size(); ++i) pageStyle[i] = juce::jlimit (0, 4, styles[i].getIntValue());
    imgRangeBox.setSelectedItemIndex (u.getProperty ("imgRange", 0), juce::sendNotificationSync);
    envHoldBox.setSelectedItemIndex (u.getProperty ("envHold", 2), juce::sendNotificationSync);
    zoomLoBox.setSelectedItemIndex (u.getProperty ("zoomLo", 0), juce::sendNotificationSync);
    zoomHiBox.setSelectedItemIndex (u.getProperty ("zoomHi", 0), juce::sendNotificationSync);
    corrViewBox.setSelectedItemIndex (u.getProperty ("corrView", 0), juce::sendNotificationSync);
    {
        auto l = juce::StringArray::fromTokens (u.getProperty ("layouts", "").toString(), ",", "");
        const int legacy = (int) u.getProperty ("layout", 2);
        for (int i = 0; i < 7; ++i) pageLayout[i] = juce::jlimit (0, 2, i < l.size() ? l[i].getIntValue() : legacy);
    }
    topBox.setSelectedItemIndex (u.getProperty ("top", 0), juce::sendNotificationSync);
    {
        const auto lines = u.getProperty ("lines", "PA").toString();
        analyserView.showPeak = lines.containsChar ('P'); analyserView.showHold = lines.containsChar ('H'); analyserView.showAvg = lines.containsChar ('A');
    }
    analyserView.zoomLink = proc.apvts.getRawParameterValue (ParamIDs::zoomLink)->load() > 0.5f;
    freezeBtn.setToggleState (u.getProperty ("freeze", false), juce::dontSendNotification);
    latchBtn.setToggleState (u.getProperty ("latch", false), juce::dontSendNotification);
    dynViewBox.setSelectedItemIndex (u.getProperty ("dynView", 0), juce::sendNotificationSync);
    psrTargetBox.setSelectedItemIndex (u.getProperty ("psrTarget", 3), juce::sendNotificationSync);
    postFilterBtn.setToggleState (u.getProperty ("postFilter", false), juce::sendNotificationSync);
    autoScaleBtn.setToggleState (u.getProperty ("autoScale", false), juce::sendNotificationSync);
    {
        const auto ism = u.getProperty ("histISM", "S").toString();
        histIBtn.setToggleState (ism.containsChar ('I'), juce::sendNotificationSync);
        histSBtn.setToggleState (ism.containsChar ('S'), juce::sendNotificationSync);
        histMBtn.setToggleState (ism.containsChar ('M'), juce::sendNotificationSync);
    }
    analyser.setFftOrder ((int) u.getProperty ("fftOrder", 13));
    {
        auto e = juce::StringArray::fromTokens (u.getProperty ("mbEdges", "").toString(), ",", "");
        if (e.size() == 5) { std::vector<double> v; for (auto& x : e) v.push_back (x.getDoubleValue()); analyser.setMultiBandEdges (v); }
    }
    for (int i = 0; i < (int) std::size (kTargets); ++i)
        if (std::abs (kTargets[i].lufs - proc.targetLufs.load()) < 0.01f) loudTargetBox.setSelectedItemIndex (i, juce::dontSendNotification);
    histWindowBox.setSelectedItemIndex (u.getProperty ("histWindow", 0), juce::sendNotificationSync);
    corrRangeBtn.setToggleState (u.getProperty ("corrRange", true), juce::sendNotificationSync);
    layoutBox.setSelectedItemIndex (u.getProperty ("layout", 2), juce::sendNotificationSync);
    rangeBox.setSelectedItemIndex (u.getProperty ("range", 2), juce::sendNotificationSync);
    holdBox.setSelectedItemIndex (u.getProperty ("hold", 2), juce::sendNotificationSync);
    weightBox.setSelectedItemIndex (u.getProperty ("weight", 1), juce::sendNotificationSync);
    showABtn.setToggleState (u.getProperty ("showA", true), juce::sendNotificationSync);
    showBBtn.setToggleState (u.getProperty ("showB", true), juce::sendNotificationSync);
    uiSize = juce::jlimit (0, 3, (int) u.getProperty ("uiSize", 1));
    compact = u.getProperty ("compact", false);
    lanesView.setPsrTargetIndex (u.getProperty ("lanesPsrTarget", 3));
    if ((int) u.getProperty ("sourcesPreset", 0) >= 0) sourcesPanel.choosePreset (u.getProperty ("sourcesPreset", 0));
    sourcesBtn.setToggleState (u.getProperty ("sources", false), juce::dontSendNotification);
    proc.phaseEngine.sourcesActive.store (sourcesBtn.getToggleState());
    setPage ((Page) juce::jlimit (0, 9, (int) u.getProperty ("page", 0)));
}

// ---------------------------------------------------------------------------------------------------------------
void RefDeckEditor::showLinesMenu()
{
    juce::PopupMenu m;
    m.addItem (1, "Peak (fast line)", true, analyserView.showPeak);
    m.addItem (2, "Hold (held peaks, time in the Hold box)", true, analyserView.showHold);
    m.addItem (3, "Average (time in the Avg box; Infinite = whole song)", true, analyserView.showAvg);
    m.addSeparator();
    m.addItem (4, "Restart the average");
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&linesBtn), [this] (int r)
    {
        if (r == 1) analyserView.showPeak = ! analyserView.showPeak;
        if (r == 2) analyserView.showHold = ! analyserView.showHold;
        if (r == 3) analyserView.showAvg = ! analyserView.showAvg;
        if (r == 4) analyser.resetSpectrum();
        if (! analyserView.showPeak && ! analyserView.showHold && ! analyserView.showAvg) analyserView.showAvg = true;
        saveUiState();
        analyserView.repaint();
    });
}

void RefDeckEditor::showZoomMenu()
{
    juce::PopupMenu m, lo, hi, top, range;
    for (int i = 0; i < (int) std::size (kZoomLo); ++i) lo.addItem (100 + i, Theme::formatHz (kZoomLo[i]), true, zoomLoBox.getSelectedItemIndex() == i);
    for (int i = 0; i < (int) std::size (kZoomHi); ++i) hi.addItem (200 + i, Theme::formatHz (kZoomHi[i]), true, zoomHiBox.getSelectedItemIndex() == i);
    m.addItem (1, "Follow the listening filter (link)", true, analyserView.zoomLink);
    m.addSubMenu ("Lowest frequency", lo, ! analyserView.zoomLink);
    m.addSubMenu ("Highest frequency", hi, ! analyserView.zoomLink);
    m.addItem (2, "Full range (20 Hz - 20 kHz)");
    if (page == Page::Spectrum)
    {
        m.addSeparator();
        const char* tops[] = { "0 dB", "+6 dB", "+12 dB", "+24 dB", "+36 dB" };
        for (int i = 0; i < 5; ++i) top.addItem (300 + i, tops[i], true, topBox.getSelectedItemIndex() == i);
        const char* ranges[] = { "36 dB", "48 dB", "60 dB", "90 dB" };
        for (int i = 0; i < 4; ++i) range.addItem (400 + i, ranges[i], true, rangeBox.getSelectedItemIndex() == i);
        m.addSubMenu ("Top of the dB scale", top);
        m.addSubMenu ("dB range shown", range);
    }
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&zoomBtn), [this] (int r)
    {
        if (r == 1) { analyserView.zoomLink = ! analyserView.zoomLink; setParamPlain (proc.apvts, ParamIDs::zoomLink, analyserView.zoomLink ? 1.0f : 0.0f); }
        if (r == 2) { zoomLoBox.setSelectedItemIndex (0); zoomHiBox.setSelectedItemIndex (0); analyserView.zoomLink = false; setParamPlain (proc.apvts, ParamIDs::zoomLink, 0.0f); }
        if (r >= 100 && r < 200) zoomLoBox.setSelectedItemIndex (r - 100);
        if (r >= 200 && r < 300) zoomHiBox.setSelectedItemIndex (r - 200);
        if (r >= 300 && r < 400) topBox.setSelectedItemIndex (r - 300);
        if (r >= 400 && r < 500) rangeBox.setSelectedItemIndex (r - 400);
        saveUiState();
        setPage (page);
    });
}

void RefDeckEditor::showAnalysisSettings (juce::PopupMenu& m)
{
    juce::PopupMenu a;
    const int order = analyser.getFftOrder();
    a.addItem (400, "FFT 4096 points (faster, less low-end detail)", true, order == 12);
    a.addItem (401, "FFT 8192 points (default)", true, order == 13);
    a.addItem (402, "FFT 16384 points (finest low end, slower response)", true, order == 14);
    a.addSeparator();
    juce::StringArray e;
    for (double v : analyser.getMultiBandEdges()) e.add (Theme::formatHz (v));
    a.addItem (410, "Multi-band ranges... (" + e.joinIntoString (" / ") + ")");
    m.addSubMenu ("Analysis", a);
}

void RefDeckEditor::editMultiBandEdges()
{
    auto* w = new juce::AlertWindow ("Multi-band ranges", "The five crossover points (Hz) between Sub, Low, Low-mid, Mid, High-mid and High.",
                                     juce::MessageBoxIconType::NoIcon, this);
    const char* names[] = { "Sub / Low", "Low / Low-mid", "Low-mid / Mid", "Mid / High-mid", "High-mid / High" };
    const auto& edges = analyser.getMultiBandEdges();
    for (int i = 0; i < 5; ++i) w->addTextEditor ("e" + juce::String (i), juce::String (juce::roundToInt (edges[(size_t) i])), names[i]);
    w->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Factory", 2);
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    w->enterModalState (true, juce::ModalCallbackFunction::create ([this, w] (int r)
    {
        if (r == 1)
        {
            std::vector<double> v;
            for (int i = 0; i < 5; ++i) v.push_back (juce::jlimit (25.0, 19000.0, w->getTextEditorContents ("e" + juce::String (i)).getDoubleValue()));
            analyser.setMultiBandEdges (v);
        }
        if (r == 2) analyser.setMultiBandEdges ({ 60, 250, 500, 2000, 6000 });
        saveUiState();
    }), true);
}

// ---------------------------------------------------------------------------------------------------------------
void RefDeckEditor::chooseReplacement (int row)
{
    auto t = proc.getTrack (row);
    if (t == nullptr) return;
    auto chooser = std::make_shared<juce::FileChooser> ((t->file.existsAsFile() ? "Replace " : "Locate ") + t->file.getFileName(),
                                                        t->file.getParentDirectory(), proc.getFormats().getWildcardForAllFormats());
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this, row, chooser] (const juce::FileChooser& fc)
    {
        auto f = fc.getResult();
        if (! f.existsAsFile()) return;
        auto t2 = proc.getTrack (row);
        if (t2 != nullptr && ! t2->file.existsAsFile()) { proc.relinkTrack (row, f); return; }   // relinking keeps everything
        askReplace (row, f);
    });
}

void RefDeckEditor::askReplace (int row, const juce::File& f)
{
    auto t = proc.getTrack (row);
    if (t == nullptr) return;
    auto* w = new juce::AlertWindow ("Replace reference",
                                     "Replace \"" + t->name + "\" with \"" + f.getFileNameWithoutExtension() + "\"?\n\n"
                                     "Keep its cues, loop, gain and playback mode (useful for a new version of the same song)?",
                                     juce::MessageBoxIconType::QuestionIcon, this);
    w->addButton ("Keep settings", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Reset settings", 2);
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    w->enterModalState (true, juce::ModalCallbackFunction::create ([this, row, f] (int r)
    {
        if (r == 1 || r == 2) { proc.replaceTrackFile (row, f, r == 1); trackList.refresh(); }
    }), true);
}

void RefDeckEditor::customTarget()
{
    auto* w = new juce::AlertWindow ("Custom loudness target", "Target in LUFS (-30 to 0), used by Match to target and the target lines:",
                                     juce::MessageBoxIconType::NoIcon, this);
    w->addTextEditor ("lufs", juce::String (proc.targetLufs.load(), 1));
    w->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    w->enterModalState (true, juce::ModalCallbackFunction::create ([this, w] (int r)
    {
        if (r != 1) return;
        const auto txt = w->getTextEditorContents ("lufs").trim();
        if (txt.isEmpty()) return;
        proc.targetLufs.store (juce::jlimit (-30.0f, 0.0f, txt.getFloatValue()));
        updateMatchModeLabels();
    }), true);
}
