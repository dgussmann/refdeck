#pragma once
#include "Theme.h"
#include "AnalyserView.h"
#include "WaveformView.h"
#include "../PluginProcessor.h"

// Big round A|B switch: click anywhere to toggle, or click a half to pick that side.
class BigABButton : public juce::Component
{
public:
    explicit BigABButton (RefDeckProcessor& p) : proc (p) { setRepaintsOnMouseActivity (true); }

    void paint (juce::Graphics& g) override
    {
        const auto r = circle();
        const bool b = proc.isMonitoringB();
        const auto col = b ? Theme::streamB : Theme::streamA;
        g.setColour (Theme::bg);
        g.fillEllipse (r.expanded (6));
        g.setGradientFill (juce::ColourGradient (col.brighter (0.25f), r.getCentreX(), r.getY(), col.darker (0.35f), r.getCentreX(), r.getBottom(), false));
        g.fillEllipse (r);
        g.setColour (isMouseOver() ? juce::Colours::white.withAlpha (0.5f) : col.brighter (0.4f).withAlpha (0.6f));
        g.drawEllipse (r, 2.0f);

        const float h = r.getHeight();
        auto text = r.withSizeKeepingCentre (r.getWidth() * 0.8f, h * 0.42f).translated (0, -h * 0.04f);
        auto left = text.removeFromLeft (text.getWidth() * 0.5f);
        g.setFont (Theme::font (h * 0.36f, true));
        g.setColour (b ? Theme::bg.withAlpha (0.45f) : Theme::bg);
        g.drawText ("A", left.withTrimmedRight (h * 0.05f), juce::Justification::centredRight);
        g.setColour (b ? Theme::bg : Theme::bg.withAlpha (0.45f));
        g.drawText ("B", text.withTrimmedLeft (h * 0.05f), juce::Justification::centredLeft);
        g.setColour (Theme::bg.withAlpha (0.7f));
        g.fillRect (juce::Rectangle<float> (r.getCentreX() - 1.5f, text.getY() + h * 0.04f, 3.0f, text.getHeight() - h * 0.08f));

        g.setFont (Theme::font (juce::jmax (11.0f, h * 0.075f), true));
        g.setColour (Theme::bg.withAlpha (0.8f));
        g.drawText (b ? "REFERENCE" : "MIX", r.withTrimmedTop (h * 0.62f).withHeight (h * 0.12f), juce::Justification::centred);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (! circle().contains (e.position)) return;
        if (e.mods.isAltDown()) proc.setMonitorB (e.position.x > circle().getCentreX());
        else proc.setMonitorB (! proc.isMonitoringB());
        repaint();
    }

private:
    juce::Rectangle<float> circle() const
    {
        const float d = (float) juce::jmin (getWidth(), getHeight()) - 14.0f;
        return getLocalBounds().toFloat().withSizeKeepingCentre (d, d);
    }
    RefDeckProcessor& proc;
};

// ---------------------------------------------------------------------------------------------------------------
class PlaybackView : public juce::Component
{
public:
    PlaybackView (RefDeckProcessor& p) : proc (p), bigAB (p), wave (p)
    {
        wave.stereo = true;
        addAndMakeVisible (bigAB);
        addAndMakeVisible (wave);

        // listening modes
        const char* modes[] = { "Stereo", "Mono", "L", "R", "Sides" };
        const char* tips[] = { "Normal stereo", "Mono sum (L+R): check mono compatibility",
                               "Left channel only (in both speakers)", "Right channel only (in both speakers)",
                               "Sides only (L-R): hear just the stereo width" };
        for (int i = 0; i < 5; ++i)
        {
            auto* b = monitorBtns.add (new juce::TextButton (modes[i]));
            b->setTooltip (tips[i]);
            b->setColour (juce::TextButton::buttonOnColourId, Theme::cue.withAlpha (0.55f));
            b->onClick = [this, i] { setParamPlain (proc.apvts, ParamIDs::monitorMode, (float) i); };
            addAndMakeVisible (b);
        }
        swapBtn.setTooltip ("Swap left and right");
        swapBtn.setColour (juce::TextButton::buttonOnColourId, Theme::cue.withAlpha (0.55f));
        swapBtn.onClick = [this] { setParamPlain (proc.apvts, ParamIDs::swapLR, proc.apvts.getRawParameterValue (ParamIDs::swapLR)->load() > 0.5f ? 0.0f : 1.0f); };
        addAndMakeVisible (swapBtn);
        sipBtn.setClickingTogglesState (true);
        sipBtn.setColour (juce::TextButton::buttonOnColourId, Theme::cue.withAlpha (0.55f));
        sipBtn.setTooltip ("Solo in place: L and R play from their own speaker only, instead of both");
        sipAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (p.apvts, ParamIDs::soloInPlace, sipBtn);
        addAndMakeVisible (sipBtn);

        matchOnBtn.setClickingTogglesState (true);
        matchOnBtn.setColour (juce::TextButton::buttonOnColourId, Theme::loop.withAlpha (0.55f));
        matchOnBtn.setTooltip ("ON: Match levels every reference.  OFF: only the selected reference");
        matchOnAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (p.apvts, ParamIDs::matchAll, matchOnBtn);
        addAndMakeVisible (matchOnBtn);

        // loop / cue
        loopBtn.setClickingTogglesState (true);
        loopBtn.setColour (juce::TextButton::buttonOnColourId, Theme::loop.withAlpha (0.6f));
        loopBtn.setTooltip ("Loop the region drawn with Shift-drag on the waveform");
        loopBtn.onClick = [this] { if (auto t = proc.getTrack (proc.getSelectedIndex())) loopOnOrCreate (proc, *t, loopBtn.getToggleState()); wave.repaint(); };
        loopTools.onChange = [this] { wave.repaint(); };
        addAndMakeVisible (loopTools);
        cueBtns.onChange = [this] { wave.repaint(); };
        addAndMakeVisible (cueBtns);
        gainSlider.setSliderStyle (juce::Slider::LinearBar);
        gainSlider.setRange (-24.0, 24.0, 0.1);
        gainSlider.setTextValueSuffix (" dB");
        gainSlider.setDoubleClickReturnValue (true, 0.0);
        gainSlider.setColour (juce::Slider::trackColourId, Theme::streamB.withAlpha (0.35f));
        gainSlider.setColour (juce::Slider::backgroundColourId, Theme::bg);
        gainSlider.setTooltip ("This reference's gain (set by Match or by hand). Drag, or double-click to reset");
        gainSlider.onValueChange = [this] { if (auto t = proc.getTrack (proc.getSelectedIndex())) t->matchGainDb.store ((float) gainSlider.getValue()); };
        addAndMakeVisible (gainSlider);
        addAndMakeVisible (loopBtn);
        cueZeroBtn.setButtonText ("To start");
        cueZeroBtn.setTooltip ("Jump to the start of the reference (cues are kept)");
        cueZeroBtn.onClick = [this] { proc.requestSeek (0.0); };
        addAndMakeVisible (cueZeroBtn);

        // sync start in bars / beats / 16ths / ms
        const char* fieldTips[] = { "Bar", "Beat", "16th", "Milliseconds" };
        for (int i = 0; i < 4; ++i)
        {
            auto* l = offsetFields.add (new juce::Label());
            styleField (*l);
            l->setTooltip (juce::String ("Sync start: ") + fieldTips[i] + " (Ableton position where the reference's cue point plays). Click to type.");
            l->onTextChange = [this] { offsetEdited(); };
            addAndMakeVisible (l);
        }
        setBtn.setTooltip ("Set the sync start to Ableton's current position");
        setBtn.onClick = [this] { proc.setSyncStartHere(); refreshFields (true); };
        resetBtn.setTooltip ("Sync start back to 1.1.1 (bar 1)");
        resetBtn.onClick = [this] { proc.setSyncStart (0.0); refreshFields (true); };
        globalBtn.setClickingTogglesState (true);
        globalBtn.setColour (juce::TextButton::buttonOnColourId, Theme::streamB.withAlpha (0.6f));
        globalBtn.setTooltip ("On: this track uses the Global sync start shared by every Global track. Off: it has its own start (handy when arrangements differ)");
        globalBtn.onClick = [this] { proc.setUseGlobalSync (globalBtn.getToggleState()); refreshFields (true); };
        addAndMakeVisible (globalBtn);
        addAndMakeVisible (setBtn);
        addAndMakeVisible (resetBtn);

        // filter type, edges, named bands
        const char* types[] = { "Band", "Low-pass", "High-pass" };
        const char* typeTips[] = { "Hear only a band of frequencies", "Hear everything below the cutoff", "Hear everything above the cutoff" };
        for (int i = 0; i < 3; ++i)
        {
            auto* b = typeBtns.add (new juce::TextButton (types[i]));
            b->setTooltip (typeTips[i]);
            b->setColour (juce::TextButton::buttonOnColourId, Theme::filter.withAlpha (0.6f));
            b->onClick = [this, i] { setParamPlain (proc.apvts, ParamIDs::filterType, (float) i); turnFilterOn(); };
            addAndMakeVisible (b);
        }
        for (auto* l : { &lowField, &highField })
        {
            styleField (*l);
            l->setTooltip ("Type a frequency, e.g. 250 or 3.2k");
            addAndMakeVisible (l);
        }
        lowField.onTextChange = [this] { edgeEdited (true); };
        highField.onTextChange = [this] { edgeEdited (false); };

        bands = factoryBands();
        loadBands (proc.uiState.getProperty ("namedBands").toString());
        for (int i = 0; i < (int) bands.size(); ++i)
        {
            auto* b = bandBtns.add (new juce::TextButton (bands[(size_t) i].name));
            b->setColour (juce::TextButton::buttonOnColourId, Theme::filter.withAlpha (0.6f));
            b->onClick = [this, i] { bandClicked (bands[(size_t) i].lo, bands[(size_t) i].hi); };
            b->addMouseListener (this, false);   // right-click menu
            addAndMakeVisible (b);
        }
        updateBandTooltips();
        spotBtn.setTooltip ("Two-octave band at the current position");
        spotBtn.setColour (juce::TextButton::buttonOnColourId, Theme::filter.withAlpha (0.6f));
        spotBtn.onClick = [this]
        {
            setParamPlain (proc.apvts, ParamIDs::filterType, 0.0f);
            setParamPlain (proc.apvts, ParamIDs::filterWidth, 2.0f);
            turnFilterOn();
        };
        addAndMakeVisible (spotBtn);

        refreshFields (true);
    }

    std::function<void()> onFilterHold;   // asks the editor to switch the listen filter's Hold on

    void tick()
    {
        const int mode = (int) proc.apvts.getRawParameterValue (ParamIDs::monitorMode)->load();
        for (int i = 0; i < monitorBtns.size(); ++i) monitorBtns[i]->setToggleState (i == mode, juce::dontSendNotification);
        swapBtn.setToggleState (proc.apvts.getRawParameterValue (ParamIDs::swapLR)->load() > 0.5f, juce::dontSendNotification);
        matchOnBtn.setButtonText (proc.isMatchAll() ? "Match all references: ON" : "Match all references: OFF");

        const int type = (int) proc.apvts.getRawParameterValue (ParamIDs::filterType)->load();
        const bool on = proc.apvts.getRawParameterValue (ParamIDs::filterOn)->load() > 0.5f;
        for (int i = 0; i < typeBtns.size(); ++i) typeBtns[i]->setToggleState (i == type, juce::dontSendNotification);
        const auto e = currentFilterRange (proc.apvts);
        for (int i = 0; i < bandBtns.size(); ++i)
            bandBtns[i]->setToggleState (on && type == 0 && std::abs (std::log2 (e.lowHz / bands[(size_t) i].lo)) < 0.02
                                                          && std::abs (std::log2 (e.highHz / bands[(size_t) i].hi)) < 0.02,
                                         juce::dontSendNotification);
        if (auto t = proc.getTrack (proc.getSelectedIndex()))
        {
            loopBtn.setToggleState (t->loopOn.load(), juce::dontSendNotification);
            if (! gainSlider.isMouseButtonDown()) gainSlider.setValue (t->matchGainDb.load(), juce::dontSendNotification);
        }
        cueBtns.repaint();

        refreshFields (false);
        bigAB.repaint();
        wave.tick();
        repaint (headerArea);
        repaint (meterArea);
        repaint (labelsArea);
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (Theme::panel);
        g.fillRoundedRectangle (getLocalBounds().toFloat(), 6);

        // ---- header: track name, file details, time ----
        auto h = headerArea;
        auto t = proc.getTrack (proc.getSelectedIndex());
        g.setColour (Theme::text);
        g.setFont (Theme::font (19.0f, true));
        auto line1 = h.removeFromTop (h.getHeight() / 2 + 2);
        auto timeArea = line1.removeFromRight (190);
        g.drawText (t ? t->name : juce::String ("No reference selected"), line1, juce::Justification::bottomLeft, true);
        if (t != nullptr && t->state.load() == RefTrack::Ready)
        {
            const double rate = proc.getSampleRateSafe() > 0 ? proc.getSampleRateSafe() : 48000.0;
            const double pos = juce::jlimit (0.0, t->lengthSec.load(), (double) t->playPos.load() / rate);
            g.setFont (Theme::font (17.0f, true));
            g.setColour (proc.refRunning.load() ? Theme::text : Theme::textDim);
            g.drawText (Theme::formatTime (pos) + "  /  " + Theme::formatTime (t->lengthSec.load()), timeArea, juce::Justification::bottomRight);

            juce::StringArray info;
            info.add (t->formatName.upToFirstOccurrenceOf (" ", false, false).toUpperCase());
            const bool wholeKHz = std::abs (std::fmod (t->sourceRate, 1000.0)) < 0.5;
            info.add (juce::String (t->sourceRate / 1000.0, wholeKHz ? 0 : 1) + " kHz");
            if (t->bitDepth > 0) info.add (juce::String (t->bitDepth) + "-bit" + (t->isFloat ? " float" : ""));
            info.add (t->numChannels == 1 ? "mono" : t->numChannels == 2 ? "stereo" : juce::String (t->numChannels) + " ch");
            info.add (juce::File::descriptionOfSizeInBytes (t->fileBytes));
            info.add (Theme::formatLufs (t->lufs.load()) + " LUFS");
            info.add (Theme::formatDb (t->truePeak.load()) + " dBTP");
            if (t->range.load() >= 0) info.add ("LRA " + juce::String (t->range.load(), 1) + " LU");
            if (std::abs (t->sourceRate - rate) > 0.5) info.add ("resampled to " + juce::String (rate / 1000.0, 1) + " kHz");
            g.setFont (Theme::font (13.0f));
            g.setColour (Theme::textDim);
            g.drawFittedText (info.joinIntoString ("  ·  "), h, juce::Justification::centredLeft, 1, 0.85f);
        }
        else if (t != nullptr)
        {
            g.setFont (Theme::font (13.0f)); g.setColour (Theme::textDim);
            g.drawText (t->state.load() == RefTrack::Failed ? "Could not read this file" : "Loading...", h, juce::Justification::centredLeft);
        }

        paintMeters (g);

        // ---- control labels ----
        g.setFont (Theme::font (11.5f, true));
        g.setColour (Theme::textDim);
        g.drawText ("SYNC START", syncLabel, juce::Justification::centredLeft);
        g.drawText ("LISTEN", filterLabel, juce::Justification::centredLeft);
        g.drawText ("BANDS", bandsLabel, juce::Justification::centredLeft);
        g.drawText ("MONITOR", monitorLabel, juce::Justification::centredLeft);
        g.drawText ("TRACK GAIN", gainLabel.reduced (4, 0), juce::Justification::centredLeft);
        g.drawText ("CUES", cuesLabel.reduced (4, 0), juce::Justification::centredLeft);
        g.setFont (Theme::font (11.5f));
        g.drawText ("Low", lowLabel, juce::Justification::centredRight);
        g.drawText ("High", highLabel, juce::Justification::centredRight);
        const char* fieldNames[] = { "bar", "beat", "16th", "ms" };
        for (int i = 0; i < offsetFields.size(); ++i)
            g.drawText (fieldNames[i], offsetFields[i]->getBounds().translated (0, offsetFields[i]->getHeight() - 2).withHeight (12), juce::Justification::centred);
        g.drawText ("at " + juce::String (proc.getHostBpm(), 1) + " BPM, " + juce::String (proc.getTimeSigNum()) + "/" + juce::String (proc.getTimeSigDen())
                        + "  =  " + Theme::formatTime (proc.getSyncStart()),
                    tempoArea, juce::Justification::centredLeft);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (10);
        auto controls = r.removeFromBottom (3 * 30 + 20 + 8 + 4);
        r.removeFromBottom (10);
        auto left = r.removeFromLeft (juce::jlimit (180, 260, getWidth() / 3));
        r.removeFromLeft (12);

        // left column: A|B, monitor modes, match on/off, I/S/M meters
        bigAB.setBounds (left.removeFromTop (juce::jlimit (90, left.getWidth(), left.getHeight() / 3)));
        left.removeFromTop (2);
        monitorLabel = left.removeFromTop (16);
        auto m1 = left.removeFromTop (26);
        const int w3 = m1.getWidth() / 3;
        for (int i = 0; i < 3; ++i) monitorBtns[i]->setBounds (m1.removeFromLeft (w3).reduced (2, 0));
        left.removeFromTop (4);
        auto m2 = left.removeFromTop (26);
        monitorBtns[3]->setBounds (m2.removeFromLeft (w3).reduced (2, 0));
        monitorBtns[4]->setBounds (m2.removeFromLeft (w3).reduced (2, 0));
        swapBtn.setBounds (m2.reduced (2, 0));
        left.removeFromTop (4);
        sipBtn.setBounds (left.removeFromTop (22).reduced (2, 0));
        left.removeFromTop (6);
        matchOnBtn.setBounds (left.removeFromTop (26).reduced (2, 0));
        left.removeFromTop (8);
        meterArea = left;

        // right: header and the big waveform
        headerArea = r.removeFromTop (48);
        r.removeFromTop (6);
        auto wbtns = r.removeFromRight (96);
        loopBtn.setBounds (wbtns.removeFromTop (34).reduced (4, 2));
        loopTools.setBounds (wbtns.removeFromTop (50).reduced (3, 1));
        cueZeroBtn.setBounds (wbtns.removeFromTop (34).reduced (4, 2));
        wbtns.removeFromTop (6);
        gainLabel = wbtns.removeFromTop (14);
        gainSlider.setBounds (wbtns.removeFromTop (26).reduced (4, 1));
        wbtns.removeFromTop (8);
        cuesLabel = wbtns.removeFromTop (14);
        cueBtns.setBounds (wbtns.removeFromTop (28).reduced (3, 1));
        wave.setBounds (r);

        // controls along the bottom, full width
        labelsArea = controls;
        const int labelW = 84;
        auto row = controls.removeFromTop (30);
        syncLabel = row.removeFromLeft (labelW);
        for (auto* f : offsetFields) f->setBounds (row.removeFromLeft (52).reduced (2, 3));
        row.removeFromLeft (8);
        setBtn.setBounds (row.removeFromLeft (56).reduced (2, 0));
        resetBtn.setBounds (row.removeFromLeft (64).reduced (2, 0));
        globalBtn.setBounds (row.removeFromLeft (68).reduced (2, 0));
        tempoArea = row.reduced (10, 0);
        controls.removeFromTop (18); // field captions
        row = controls.removeFromTop (30);
        filterLabel = row.removeFromLeft (labelW);
        const int tw = juce::jlimit (60, 84, (row.getWidth() - 250) / 3);
        for (auto* b : typeBtns) b->setBounds (row.removeFromLeft (tw).reduced (2, 0));
        row.removeFromLeft (10);
        lowLabel = row.removeFromLeft (34); row.removeFromLeft (4);
        lowField.setBounds (row.removeFromLeft (76).reduced (0, 3));
        highLabel = row.removeFromLeft (42); row.removeFromLeft (4);
        highField.setBounds (row.removeFromLeft (76).reduced (0, 3));
        controls.removeFromTop (8);
        row = controls.removeFromTop (30);
        bandsLabel = row.removeFromLeft (labelW);
        const int bw = juce::jmin (90, row.getWidth() / (bandBtns.size() + 1));
        for (auto* b : bandBtns) b->setBounds (row.removeFromLeft (bw).reduced (2, 0));
        spotBtn.setBounds (row.removeFromLeft (bw).reduced (2, 0));
    }

private:
    struct NamedBand { const char* name; double lo, hi; };
    static std::vector<NamedBand> factoryBands()
    {
        return { { "Sub", 20, 60 }, { "Bass", 60, 250 }, { "Low Mid", 250, 800 }, { "Mid", 800, 3000 }, { "High", 3000, 20000 } };
    }
    std::vector<NamedBand> bands;

    // "lo-hi,lo-hi,..." <-> the named bands' edges
    juce::String bandsToString() const
    {
        juce::StringArray a;
        for (auto& b : bands) a.add (juce::String (b.lo, 1) + "-" + juce::String (b.hi, 1));
        return a.joinIntoString (",");
    }
    void loadBands (const juce::String& s)
    {
        auto parts = juce::StringArray::fromTokens (s, ",", "");
        if (parts.size() != (int) bands.size()) return;
        for (int i = 0; i < parts.size(); ++i)
        {
            const double lo = parts[i].upToFirstOccurrenceOf ("-", false, false).getDoubleValue();
            const double hi = parts[i].fromFirstOccurrenceOf ("-", false, false).getDoubleValue();
            if (lo > 0 && hi > lo) { bands[(size_t) i].lo = lo; bands[(size_t) i].hi = hi; }
        }
    }
    static juce::File userBandsFile()
    {
        return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("RefDeck").getChildFile ("NamedBands.txt");
    }
    void bandsChanged()
    {
        proc.uiState.setProperty ("namedBands", bandsToString(), nullptr);
        updateBandTooltips();
    }
    void updateBandTooltips()
    {
        for (int i = 0; i < bandBtns.size() && i < (int) bands.size(); ++i)
            bandBtns[i]->setTooltip (Theme::formatHz (bands[(size_t) i].lo) + " - " + Theme::formatHz (bands[(size_t) i].hi)
                                     + ". Click again to turn off. Type new Low/High edges while it's on to change it. Right-click for defaults");
    }
    int activeBandIndex() const
    {
        if (proc.apvts.getRawParameterValue (ParamIDs::filterOn)->load() < 0.5f || (int) proc.apvts.getRawParameterValue (ParamIDs::filterType)->load() != 0) return -1;
        const auto e = currentFilterRange (proc.apvts);
        for (int i = 0; i < (int) bands.size(); ++i)
            if (std::abs (std::log2 (e.lowHz / bands[(size_t) i].lo)) < 0.02 && std::abs (std::log2 (e.highHz / bands[(size_t) i].hi)) < 0.02) return i;
        return -1;
    }

public:
    void mouseDown (const juce::MouseEvent& e) override
    {
        const int i = bandBtns.indexOf (dynamic_cast<juce::TextButton*> (e.eventComponent));
        if (i < 0 || ! e.mods.isPopupMenu()) return;
        juce::PopupMenu m;
        const auto factory = factoryBands();
        m.addItem (1, juce::String ("Restore ") + bands[(size_t) i].name + " (" + Theme::formatHz (factory[(size_t) i].lo) + " - " + Theme::formatHz (factory[(size_t) i].hi) + ")");
        m.addItem (2, "Restore all bands to factory");
        m.addSeparator();
        m.addItem (3, "Save all bands as my defaults");
        m.addItem (4, "Restore all bands to my defaults", userBandsFile().existsAsFile());
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (bandBtns[i]), [this, i] (int r)
        {
            const auto f = factoryBands();
            if (r == 1) bands[(size_t) i] = f[(size_t) i];
            if (r == 2) bands = f;
            if (r == 3) { userBandsFile().getParentDirectory().createDirectory(); userBandsFile().replaceWithText (bandsToString()); }
            if (r == 4) loadBands (userBandsFile().loadFileAsString());
            bandsChanged();
        });
    }
private:

    static void styleField (juce::Label& l)
    {
        l.setEditable (true, true, false);
        l.setJustificationType (juce::Justification::centred);
        l.setFont (Theme::font (13.5f, true));
        l.setColour (juce::Label::backgroundColourId, Theme::bg);
        l.setColour (juce::Label::outlineColourId, Theme::grid);
        l.setColour (juce::Label::textColourId, Theme::text);
        l.setColour (juce::Label::backgroundWhenEditingColourId, Theme::bg);
        l.setColour (juce::Label::textWhenEditingColourId, Theme::text);
        l.setColour (juce::Label::outlineWhenEditingColourId, Theme::filter);
        l.setColour (juce::TextEditor::highlightColourId, Theme::filter.withAlpha (0.4f));
    }

    void turnFilterOn()
    {
        setParamPlain (proc.apvts, ParamIDs::filterOn, 1.0f);
        if (onFilterHold) onFilterHold();
    }

    void setBand (double lo, double hi)
    {
        lo = juce::jlimit (10.0, 22000.0, lo);
        hi = juce::jlimit (lo * 2.0, 40000.0, hi);   // at least one octave
        setParamPlain (proc.apvts, ParamIDs::filterType, 0.0f);
        setParamPlain (proc.apvts, ParamIDs::filterWidth, (float) juce::jlimit (1.0, 10.0, std::log2 (hi / lo)));
        setParamPlain (proc.apvts, ParamIDs::filterFreq, (float) juce::jlimit (20.0, 20000.0, std::sqrt (lo * hi)));
    }

    void bandClicked (double lo, double hi)
    {
        const auto e = currentFilterRange (proc.apvts);
        const bool same = proc.apvts.getRawParameterValue (ParamIDs::filterOn)->load() > 0.5f
                          && (int) proc.apvts.getRawParameterValue (ParamIDs::filterType)->load() == 0
                          && std::abs (std::log2 (e.lowHz / lo)) < 0.02 && std::abs (std::log2 (e.highHz / hi)) < 0.02;
        if (same) { setParamPlain (proc.apvts, ParamIDs::filterOn, 0.0f); return; }
        setBand (lo, hi);
        turnFilterOn();
    }

    static double parseHz (const juce::String& s)
    {
        auto t = s.trim().toLowerCase().removeCharacters (" hz,");
        double mult = 1.0;
        if (t.endsWithChar ('k')) { mult = 1000.0; t = t.dropLastCharacters (1); }
        return t.getDoubleValue() * mult;
    }

    void edgeEdited (bool low)
    {
        const double v = parseHz ((low ? lowField : highField).getText());
        if (v <= 0) { refreshFields (true); return; }
        const int type = (int) proc.apvts.getRawParameterValue (ParamIDs::filterType)->load();
        if (type == 1 || type == 2) setParamPlain (proc.apvts, ParamIDs::filterFreq, (float) juce::jlimit (20.0, 20000.0, v));
        else
        {
            const int named = activeBandIndex();   // typing new edges while a named band is on edits that band
            const auto e = currentFilterRange (proc.apvts);
            if (low) setBand (v, std::max (e.highHz, v * 2.0));
            else     setBand (std::min (e.lowHz, v / 2.0), v);
            if (named >= 0)
            {
                const auto n = currentFilterRange (proc.apvts);
                bands[(size_t) named].lo = n.lowHz; bands[(size_t) named].hi = n.highHz;
                bandsChanged();
            }
        }
        turnFilterOn();
        refreshFields (true);
    }

    void offsetEdited()
    {
        refdeck::BarsBeats b;
        b.bar = juce::jmax (1, offsetFields[0]->getText().getIntValue());
        b.beat = juce::jmax (1, offsetFields[1]->getText().getIntValue());
        b.sixteenth = juce::jmax (1, offsetFields[2]->getText().getIntValue());
        b.ms = juce::jmax (0.0, offsetFields[3]->getText().getDoubleValue());
        proc.setSyncStart (refdeck::barsBeatsToSeconds (b, proc.getHostBpm(), proc.getTimeSigNum(), proc.getTimeSigDen()));
        refreshFields (true);
    }

    void refreshFields (bool force)
    {
        auto anyEditing = [this]
        {
            for (auto* f : offsetFields) if (f->isBeingEdited()) return true;
            return lowField.isBeingEdited() || highField.isBeingEdited();
        };
        if (! force && anyEditing()) return;

        const auto b = refdeck::secondsToBarsBeats (proc.getSyncStart(), proc.getHostBpm(), proc.getTimeSigNum(), proc.getTimeSigDen());
        if (auto t = proc.getTrack (proc.getSelectedIndex())) globalBtn.setToggleState (t->useGlobalSync.load(), juce::dontSendNotification);
        const juce::String vals[] = { juce::String (b.bar), juce::String (b.beat), juce::String (b.sixteenth), juce::String (juce::roundToInt (b.ms)) };
        for (int i = 0; i < 4; ++i) offsetFields[i]->setText (vals[i], juce::dontSendNotification);

        const int type = (int) proc.apvts.getRawParameterValue (ParamIDs::filterType)->load();
        const auto e = currentFilterRange (proc.apvts);
        lowField.setText (type == 1 ? juce::String ("-") : Theme::formatHz (e.lowHz), juce::dontSendNotification);
        highField.setText (type == 2 ? juce::String ("-") : Theme::formatHz (e.highHz), juce::dontSendNotification);
        lowField.setEnabled (type != 1);
        highField.setEnabled (type != 2);
    }

    // I / S / M loudness bars for A and B (post-match)
    void paintMeters (juce::Graphics& g)
    {
        auto r = meterArea;
        if (r.getHeight() < 60) return;
        float gb = 0.0f;
        if (auto t = proc.getTrack (proc.getSelectedIndex())) gb = proc.getTrackMatch (*t);
        auto group = [&] (juce::Rectangle<int> area, const refdeck::LoudnessMeter& m, float gain, juce::Colour col, const char* name, bool live)
        {
            g.setColour (col); g.setFont (Theme::font (13.0f, true));
            g.drawText (name, area.removeFromTop (16), juce::Justification::centred);
            const float vals[] = { m.getIntegrated(), live ? m.shortTerm.load() : -100.0f, live ? m.momentary.load() : -100.0f };
            const char* labels[] = { "I", "S", "M" };
            auto valueRow = area.removeFromTop (16);
            auto labelRow = area.removeFromBottom (16);
            const int w = area.getWidth() / 3;
            const float tgt = proc.targetLufs.load();
            for (int i = 0; i < 3; ++i)
            {
                const float v = vals[i] > -99 ? vals[i] + gain : -100.0f;
                auto bar = area.removeFromLeft (w).reduced (3, 0).toFloat();
                g.setColour (Theme::bg); g.fillRoundedRectangle (bar, 3);
                const float lo = proc.apvts.getRawParameterValue (ParamIDs::meterZoom)->load() > 0.5f ? -18.0f : -48.0f;
                auto yFor = [&bar, lo] (float x) { return juce::jmap (juce::jlimit (lo, 0.0f, x), lo, 0.0f, bar.getBottom(), bar.getY()); };
                if (v > -99)
                {
                    const float yT = yFor (tgt);
                    g.setColour (col.withAlpha (i == 0 ? 0.95f : 0.65f));
                    g.fillRect (bar.withTop (std::max (yFor (v), yT)).reduced (2, 0));
                    if (yFor (v) < yT) { g.setColour (Theme::warn.withAlpha (0.9f)); g.fillRect (bar.withTop (yFor (v)).withBottom (yT).reduced (2, 0)); }
                }
                g.setColour (Theme::cue.withAlpha (0.7f));
                g.drawHorizontalLine ((int) yFor (tgt), bar.getX(), bar.getRight());
                g.setColour (Theme::text); g.setFont (Theme::font (11.5f, true));
                g.drawText (Theme::formatLufs (v), valueRow.removeFromLeft (w), juce::Justification::centred);
                g.setColour (Theme::textDim); g.setFont (Theme::font (11.5f));
                g.drawText (labels[i], labelRow.removeFromLeft (w), juce::Justification::centred);
            }
        };
        auto a = r.removeFromLeft (r.getWidth() / 2 - 4);
        r.removeFromLeft (8);
        group (a, proc.meterA, proc.getMatchGainA(), Theme::streamA, "A  LUFS", true);
        group (r, proc.meterB, gb, Theme::streamB, "B  LUFS", proc.refRunning.load());
    }

    RefDeckProcessor& proc;
    BigABButton bigAB;
    WaveformView wave;
    juce::OwnedArray<juce::TextButton> monitorBtns, typeBtns, bandBtns;
    juce::TextButton swapBtn { "Swap" }, loopBtn { "Loop" }, cueZeroBtn { "Cue to start" }, matchOnBtn { "Match all references: ON" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> matchOnAtt;
    juce::TextButton setBtn { "Set" }, resetBtn { "Reset" }, spotBtn { "Spot" }, globalBtn { "Global" };
    juce::OwnedArray<juce::Label> offsetFields;
    juce::TextButton sipBtn { "L / R in place" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> sipAtt;
    CueButtons cueBtns { proc };
    LoopTools loopTools { proc };
    juce::Slider gainSlider;
    juce::Rectangle<int> gainLabel, cuesLabel;
    juce::Label lowField, highField;
    juce::Rectangle<int> headerArea, meterArea, labelsArea, syncLabel, filterLabel, bandsLabel, monitorLabel, lowLabel, highLabel, tempoArea;
};
