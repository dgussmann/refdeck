#include "PluginEditor.h"

namespace
{
    const juce::Point<int> kSizes[] = { { 980, 620 }, { 1160, 720 }, { 1380, 850 }, { 1640, 1000 } };
    const juce::Point<int> kCompactSize { 760, 92 };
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
    const Page kPageOrder[] = { Page::Playback, Page::Spectrum, Page::Stereo, Page::StereoImage, Page::Correlation, Page::Dynamics, Page::Loudness };
    const float kImgRanges[] = { 1.0f, 0.75f, 0.5f, 0.36f, 0.25f };
    const float kEnvHolds[] = { 0.5f, 1.0f, 2.0f, 5.0f, 10.0f };
    const double kZoomLo[] = { 20, 30, 50, 100, 200, 500, 1000 };
    const double kZoomHi[] = { 20000, 16000, 10000, 5000, 2000, 1000, 500 };
    const double kHistWindows[] = { 0, 10, 30, 60, 180, 600 };
    const float kNudges[] = { -50, -40, -30, -20, -10, -5, 0, 5, 10, 20, 30, 40, 50 };
}

RefDeckEditor::RefDeckEditor (RefDeckProcessor& p) : AudioProcessorEditor (p), proc (p)
{
    setLookAndFeel (&lnf);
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
    resetMetersBtn.onClick = [this] { proc.meterA.requestReset(); proc.meterB.requestReset(); analyserView.resetHistory(); analyser.resetHistory(); };
    settingsBtn.onClick = [this] { showSettingsMenu(); };
    compactBtn.onClick = [this] { setCompact (! compact); };
    matchInfo.setFont (Theme::font (12.0f));
    matchInfo.setColour (juce::Label::textColourId, Theme::textDim);

    for (auto* c : std::initializer_list<juce::Component*> { &prevBtn, &nextBtn, &modeBox, &playBtn, &syncHereBtn, &matchModeBox, &matchBtn,
                                                              &clearMatchBtn, &resetMetersBtn, &settingsBtn, &compactBtn, &matchInfo })
        addAndMakeVisible (c);

    // ---- analysis header ----
    const char* pageNames[] = { "Playback", "Spectrum", "Stereo", "Stereo Image", "Correlation", "Dynamics", "Loudness" };
    for (int i = 0; i < 7; ++i)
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
    pageBtns[4]->setTooltip ("Phase correlation per band: +1 mono-compatible, 0 wide, below 0 phase problems");
    pageBtns[5]->setTooltip ("Dynamics per band: peak-to-average level over the last 3 s");

    imgRangeBox.addItemList ({ "100%", "75%", "50%", "36%", "25%" }, 1);
    imgRangeBox.setTooltip ("Range (horizontal zoom): a smaller range magnifies small left/right differences");
    imgRangeBox.onChange = [this] { analyserView.imageRange = kImgRanges[juce::jmax (0, imgRangeBox.getSelectedItemIndex())]; saveUiState(); };
    envHoldBox.addItemList ({ "Hold 0.5 s", "Hold 1 s", "Hold 2 s", "Hold 5 s", "Hold 10 s" }, 1);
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
    histWindowBox.onChange = [this] { analyserView.historySeconds = kHistWindows[juce::jmax (0, histWindowBox.getSelectedItemIndex())]; saveUiState(); };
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
    layoutBox.onChange = [this] { analyserView.layout = (Layout) layoutBox.getSelectedItemIndex(); saveUiState(); };
    rangeBox.addItemList ({ "36 dB", "48 dB", "60 dB", "90 dB" }, 1);
    rangeBox.setTooltip ("Spectrum display range");
    rangeBox.onChange = [this] { const float r[] = { 36, 48, 60, 90 }; analyserView.rangeDb = r[juce::jmax (0, rangeBox.getSelectedItemIndex())]; saveUiState(); };
    holdBox.addItemList ({ "0.1 s", "0.3 s", "0.6 s", "1 s", "2 s", "5 s" }, 1);
    holdBox.onChange = [this] { const float h[] = { 0.1f, 0.3f, 0.6f, 1, 2, 5 }; analyser.setHoldSeconds (h[juce::jmax (0, holdBox.getSelectedItemIndex())]); saveUiState(); };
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

    // ---- main panels ----
    for (auto* c : std::initializer_list<juce::Component*> { &analyserView, &trackList, &waveform, &meters, &filterBar, &loopBtn, &cueZeroBtn })
        addAndMakeVisible (c);
    addChildComponent (playbackView);
    playbackView.onFilterHold = [this] { filterBar.setHold (true); };
    matchInfo.toFront (false);
    loopBtn.setClickingTogglesState (true);
    loopBtn.setColour (juce::TextButton::buttonOnColourId, Theme::loop.withAlpha (0.6f));
    loopBtn.setTooltip ("Loop the region you drew with Shift-drag on the waveform");
    loopBtn.onClick = [this] { if (auto t = proc.getTrack (proc.getSelectedIndex())) t->loopOn.store (loopBtn.getToggleState()); };
    cueZeroBtn.onClick = [this] { if (auto t = proc.getTrack (proc.getSelectedIndex())) { t->cueSec.store (0.0); proc.requestSeek (0.0); } };
    waveform.onChange = [this] { if (auto t = proc.getTrack (proc.getSelectedIndex())) loopBtn.setToggleState (t->loopOn.load(), juce::dontSendNotification); };

    // ---- compact ----
    compactTrackBox.onChange = [this] { if (compactTrackBox.getSelectedItemIndex() >= 0) proc.selectTrack (compactTrackBox.getSelectedItemIndex()); };
    compactReadout.setFont (Theme::font (13.0f, true));
    compactReadout.setJustificationType (juce::Justification::centred);
    addChildComponent (compactTrackBox);
    addChildComponent (compactReadout);

    loadUiState();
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
    auto r = getLocalBounds();
    if (compact)
    {
        r = r.reduced (8);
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
        cueZeroBtn.setBounds (btns.reduced (4, 2));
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
        for (auto* c : std::initializer_list<juce::Component*> { &corrViewBox, &styleBox, &layoutBox, &rangeBox, &imgRangeBox, &corrRangeBtn, &holdBox, &envHoldBox,
                                                                 &zoomLoBox, &zoomHiBox, &histWindowBox, &weightBox })
            if (c->isVisible()) boxes.add (c);
        const int w = boxes.isEmpty() ? 0 : juce::jmin (130, row2.getWidth() / boxes.size());
        for (auto* c : boxes) c->setBounds (row2.removeFromLeft (w).reduced (1, 0));
    }
    r.removeFromTop (4);
    analyserView.setBounds (r);

    // the Playback page takes the graph, options row and waveform strip
    const int top = pageBtns[0]->getBottom() + 4;
    playbackView.setBounds (r.getX(), top, r.getWidth(), bottomStrip.getBottom() - top);
}

// ---------------------------------------------------------------------------------------------------------------
void RefDeckEditor::timerCallback()
{
    analyser.update (proc, 1.0 / 30.0);
    if (! compact)
    {
        if (page == Page::Playback) playbackView.tick(); else analyserView.tick();
        meters.tick();
        waveform.tick();
        filterBar.tick();
    }
    updateABButtons();
    matchOnBtn.setButtonText (proc.isMatchAll() ? "Match all: ON" : "Match all: OFF");
    if (std::abs (shownTarget - proc.targetLufs.load()) > 0.01f) updateMatchModeLabels();

    const int n = proc.getNumTracks(), sel = proc.getSelectedIndex();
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

void RefDeckEditor::filesDropped (const juce::StringArray& files, int, int)
{
    dragHover = false;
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
    syncHereBtn.setVisible (! compact && m == (int) PlayMode::Sync);
    resized();
}

void RefDeckEditor::setPage (Page p)
{
    page = p;
    analyserView.page = p;
    for (int i = 0; i < pageBtns.size(); ++i) pageBtns[i]->setToggleState (kPageOrder[i] == p, juce::dontSendNotification);
    const bool pb = p == Page::Playback;
    const bool img = p == Page::StereoImage;
    const bool corr = p == Page::Correlation;
    const bool hist = corr && analyserView.corrHistory;
    const bool freqPage = p != Page::Loudness && ! pb;
    const bool full = ! compact;
    styleBox.setVisible (freqPage && ! hist && full);
    layoutBox.setVisible (freqPage && full);
    weightBox.setVisible (freqPage && ! img && ! corr && full);
    rangeBox.setVisible (p == Page::Spectrum && full);
    imgRangeBox.setVisible (img && full);
    envHoldBox.setVisible ((img || (corr && ! hist)) && full);
    for (auto* c : std::initializer_list<juce::Component*> { &zoomLoBox, &zoomHiBox }) c->setVisible ((img || (corr && ! hist)) && full);
    corrViewBox.setVisible (corr && full);
    corrRangeBtn.setVisible (corr && ! hist && full);
    histWindowBox.setVisible (hist && full);
    holdBox.setTooltip (img || corr ? "Average: how smoothly the lines follow the music" : "Meter hold / averaging time");
    for (auto* c : std::initializer_list<juce::Component*> { &analyserView, &waveform, &loopBtn, &cueZeroBtn, &holdBox, &showABtn, &showBBtn })
        c->setVisible (! pb && ! compact);
    playbackView.setVisible (pb && ! compact);
    if (freqPage)
    {
        styleBox.setSelectedItemIndex (pageStyle[(int) p], juce::dontSendNotification);
        analyser.setStyle ((refdeck::GraphStyle) pageStyle[(int) p]);
        weightBox.setEnabled (pageStyle[(int) p] == 0);
    }
    analyserView.repaint();
    resized();
}

void RefDeckEditor::updateMatchModeLabels()
{
    shownTarget = proc.targetLufs.load();
    matchModeBox.changeItemText (3, "To target (" + juce::String (shownTarget, 0) + " LUFS)");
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
    m.addSubMenu ("Target loudness (" + juce::String (proc.targetLufs.load(), 0) + " LUFS)", targets);
    m.addSeparator();
    m.addSectionHeader ("Sync mode");
    m.addItem (2, "Set sync start to Ableton's current position (" + Theme::formatTime (proc.getHostTimeSec()) + ")");
    m.addItem (3, "Reset sync start to 0:00 (currently " + Theme::formatTime (proc.syncStartSec.load()) + ")");
    juce::PopupMenu nudge;
    for (int i = 0; i < (int) std::size (kNudges); ++i)
        nudge.addItem (200 + i, (kNudges[i] > 0 ? "+" : "") + juce::String (kNudges[i], 0) + " ms", true, std::abs (proc.nudgeMs.load() - kNudges[i]) < 0.01f);
    m.addSubMenu ("Sync offset / delay compensation (" + juce::String (proc.nudgeMs.load(), 0) + " ms)", nudge);
    m.addSeparator();
    juce::PopupMenu sizes;
    const char* sizeNames[] = { "S", "M", "L", "XL" };
    for (int i = 0; i < 4; ++i) sizes.addItem (300 + i, sizeNames[i], true, uiSize == i && ! compact);
    m.addSubMenu ("Window size", sizes);
    m.addSeparator();
    m.addItem (4, "RefDeck " + juce::String (JucePlugin_VersionString), false, false);

    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&settingsBtn), [this] (int r)
    {
        if (r == 1) proc.revertToAOnClose.store (! proc.revertToAOnClose.load());
        if (r == 2) proc.setSyncStartHere();
        if (r == 3) proc.syncStartSec.store (0.0);
        if (r >= 100 && r < 100 + (int) std::size (kTargets))
        {
            proc.targetLufs.store (kTargets[r - 100].lufs);
            updateMatchModeLabels();
            // re-apply if already matching to the target, so the new target takes effect straight away
            if (matchModeBox.getSelectedItemIndex() == (int) refdeck::MatchMode::Target && std::abs (proc.getStoredMatchGainA()) > 0.001f) doMatch();
        }
        if (r >= 200 && r < 200 + (int) std::size (kNudges)) proc.nudgeMs.store (kNudges[r - 200]);
        if (r >= 300 && r < 304) { if (compact) setCompact (false); setUiSize (r - 300); }
    });
}

void RefDeckEditor::setUiSize (int i)
{
    uiSize = juce::jlimit (0, 3, i);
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
    setPage ((Page) juce::jlimit (0, 6, (int) u.getProperty ("page", 0)));
}
