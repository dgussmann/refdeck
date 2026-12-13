#pragma once
#include "Theme.h"
#include "AnalyserView.h"
#include "../PluginProcessor.h"

// ---------------------------------------------------------------------------------------------------------------
// Right-hand meters: A and B loudness bars (short-term LUFS, post-match), output peak, and the A/B level faders.
class MeterPanel : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit MeterPanel (RefDeckProcessor& p) : proc (p)
    {
        for (auto* s : { &faderA, &faderB })
        {
            s->setSliderStyle (juce::Slider::LinearVertical);
            s->setTextBoxStyle (juce::Slider::TextBoxBelow, false, 56, 18);
            s->setDoubleClickReturnValue (true, 0.0);
            addAndMakeVisible (s);
        }
        faderA.setColour (juce::Slider::thumbColourId, Theme::streamA);
        faderB.setColour (juce::Slider::thumbColourId, Theme::streamB);
        attA = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (p.apvts, ParamIDs::levelA, faderA);
        attB = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (p.apvts, ParamIDs::levelB, faderB);
        setTooltip ("Double-click the meters to zoom the scale (-48 / -18 dB). OUT: light bar = peak, solid = RMS; "
                    "the numbers under it hold the highest peak (Pk) and RMS (Rm) of the louder channel: click them to reset");

        monitorBox.addItemList ({ "Stereo", "Mono", "Left", "Right", "Sides" }, 1);
        monitorBox.setTooltip ("Monitor: Mono checks mono compatibility, Sides plays only the stereo (L-R) part. Applies to A and B");
        monitorAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (p.apvts, ParamIDs::monitorMode, monitorBox);
        swapBtn.setClickingTogglesState (true);
        swapBtn.setTooltip ("Swap left and right");
        swapBtn.setColour (juce::TextButton::buttonOnColourId, Theme::cue.withAlpha (0.55f));
        swapAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (p.apvts, ParamIDs::swapLR, swapBtn);
        addAndMakeVisible (monitorBox);
        addAndMakeVisible (swapBtn);
    }

    void tick()
    {
        const float decay = 0.86f;
        const float pl = proc.outPeakL.exchange (0.0f), pr = proc.outPeakR.exchange (0.0f);
        peakL = std::max (pl, peakL * decay);
        peakR = std::max (pr, peakR * decay);
        holdPkL = std::max (holdPkL, pl); holdPkR = std::max (holdPkR, pr);
        const float a = 0.105f;   // ~300 ms RMS ballistics at 30 Hz
        rmsL += (proc.outRmsL.load() - rmsL) * a;
        rmsR += (proc.outRmsR.load() - rmsR) * a;
        holdRmsL = std::max (holdRmsL, rmsL); holdRmsR = std::max (holdRmsR, rmsR);
        // a non-stereo monitor mode is easy to forget: highlight it
        const bool special = monitorBox.getSelectedItemIndex() > 0 || swapBtn.getToggleState();
        monitorBox.setColour (juce::ComboBox::backgroundColourId, special ? Theme::cue.withAlpha (0.45f) : Theme::panelHi);
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (Theme::panel); g.fillRoundedRectangle (getLocalBounds().toFloat(), 6);
        auto r = meterArea;
        const int w = r.getWidth() / 3;
        float trackMatch = 0.0f;
        if (auto t = proc.getTrack (proc.getSelectedIndex())) trackMatch = proc.getTrackMatch (*t);
        drawLufsBar (g, r.removeFromLeft (w).reduced (3, 0), proc.meterA, proc.getMatchGainA(), Theme::streamA, "A", true);
        drawLufsBar (g, r.removeFromLeft (w).reduced (3, 0), proc.meterB, trackMatch, Theme::streamB, "B", proc.refRunning.load());
        drawPeak (g, r.reduced (3, 0));

        g.setColour (Theme::textDim); g.setFont (Theme::font (11.0f, true));
        g.drawText ("LEVEL", faderLabel, juce::Justification::centred);
        g.drawText ("MONITOR", monitorLabel, juce::Justification::centredLeft);
        g.drawText ("A", faderA.getBounds().withHeight (14).translated (0, -14), juce::Justification::centred);
        g.drawText ("B", faderB.getBounds().withHeight (14).translated (0, -14), juce::Justification::centred);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (8);
        r.removeFromTop (4);
        auto faders = r.removeFromBottom (juce::jmin (190, r.getHeight() / 2));
        faderLabel = faders.removeFromTop (14);
        faders.removeFromTop (14);
        r.removeFromBottom (6);
        auto mon = r.removeFromBottom (26);
        swapBtn.setBounds (mon.removeFromRight (46));
        mon.removeFromRight (4);
        monitorBox.setBounds (mon);
        monitorLabel = r.removeFromBottom (14);
        faderA.setBounds (faders.removeFromLeft (faders.getWidth() / 2).reduced (2, 0));
        faderB.setBounds (faders.reduced (2, 0));
        r.removeFromBottom (8);
        meterArea = r;
    }

private:
    void drawLufsBar (juce::Graphics& g, juce::Rectangle<int> r, const refdeck::LoudnessMeter& m, float gain, juce::Colour c,
                      const juce::String& name, bool live)
    {
        g.setColour (c); g.setFont (Theme::font (12.0f, true));
        g.drawText (name, r.removeFromTop (16), juce::Justification::centred);
        auto readout = r.removeFromBottom (44);
        auto bar = r.toFloat();
        g.setColour (Theme::bg); g.fillRoundedRectangle (bar, 3);
        const float lo = zoomed() ? -18.0f : -48.0f;
        auto yFor = [&bar, lo] (float v) { return juce::jmap (juce::jlimit (lo, 0.0f, v), lo, 0.0f, bar.getBottom(), bar.getY()); };
        const float st = m.shortTerm.load(), mo = m.momentary.load();
        const float tgtLevel = proc.targetLufs.load();
        if (live && st > -99)
        {
            const float y = yFor (st + gain), yT = yFor (tgtLevel);
            g.setColour (c.withAlpha (0.8f));
            g.fillRect (juce::Rectangle<float>::leftTopRightBottom (bar.getX() + 2, std::max (y, yT), bar.getRight() - 2, bar.getBottom() - 1));
            if (y < yT) // the part above the target shows red
            {
                g.setColour (Theme::warn.withAlpha (0.9f));
                g.fillRect (juce::Rectangle<float>::leftTopRightBottom (bar.getX() + 2, y, bar.getRight() - 2, yT));
            }
        }
        if (live && mo > -99) { g.setColour (juce::Colours::white); g.fillRect (bar.getX() + 2, yFor (mo + gain) - 1, bar.getWidth() - 4, 2.0f); }
        const float tgt = proc.targetLufs.load();
        g.setColour (Theme::cue.withAlpha (0.7f)); g.drawHorizontalLine ((int) yFor (tgt), bar.getX(), bar.getRight());

        const float I = m.getIntegrated();
        g.setFont (Theme::font (11.0f));
        g.setColour (Theme::text);
        g.drawText ("S " + Theme::formatLufs (live && st > -99 ? st + gain : -100.0f), readout.removeFromTop (14), juce::Justification::centred);
        g.drawText ("I " + Theme::formatLufs (I > -99 ? I + gain : -100.0f), readout.removeFromTop (14), juce::Justification::centred);
        const float tp = m.truePeakMax.load();
        g.setColour (tp + gain > -1.0f && tp > -99 ? Theme::warn : Theme::textDim);
        g.drawText ("TP " + Theme::formatDb (tp > -99 ? tp + gain : -100.0f), readout.removeFromTop (14), juce::Justification::centred);
    }

    void drawPeak (juce::Graphics& g, juce::Rectangle<int> r)
    {
        g.setColour (Theme::textDim); g.setFont (Theme::font (12.0f, true));
        g.drawText ("OUT", r.removeFromTop (16), juce::Justification::centred);
        auto readout = r.removeFromBottom (44);
        outReadout = readout;
        auto bar = r.toFloat();
        g.setColour (Theme::bg); g.fillRoundedRectangle (bar, 3);
        auto half = bar.reduced (2, 1);
        auto lBar = half.removeFromLeft (half.getWidth() / 2 - 1); half.removeFromLeft (2);
        const float lo = zoomed() ? -18.0f : -48.0f;
        auto yOf = [lo] (float db, juce::Rectangle<float> rect) { return juce::jmap (juce::jlimit (lo, 3.0f, db), lo, 3.0f, rect.getBottom(), rect.getY()); };
        const std::pair<float, float> lr[] = { { peakL, rmsL }, { peakR, rmsR } };
        for (int ch = 0; ch < 2; ++ch)
        {
            auto rect = ch == 0 ? lBar : half;
            const float pdb = refdeck::gainToDb (lr[ch].first), rdb = refdeck::gainToDb (lr[ch].second);
            g.setColour (Theme::text.withAlpha (0.35f));                    // peak: light
            g.fillRect (rect.withTop (yOf (pdb, rect)));
            g.setColour (Theme::text.withAlpha (0.8f));                     // RMS: solid
            g.fillRect (rect.withTop (yOf (rdb, rect)));
            g.setColour (pdb > -0.1f ? Theme::warn : Theme::text);
            g.fillRect (rect.getX(), yOf (pdb, rect) - 1.0f, rect.getWidth(), 2.0f);
        }
        // held maximums since the last click (click here to reset)
        g.setFont (Theme::font (10.5f));
        auto line = [&] (const juce::String& label, float l, float rr, bool warn)
        {
            auto row = readout.removeFromTop (14);
            g.setColour (Theme::textDim); g.drawText (label, row.removeFromLeft (16), juce::Justification::centredLeft);
            g.setColour (warn ? Theme::warn : Theme::text);
            g.drawText (Theme::formatDb (refdeck::gainToDb (std::max (l, rr))), row, juce::Justification::centredRight);   // louder channel
        };
        line ("Pk", holdPkL, holdPkR, std::max (holdPkL, holdPkR) > 0.99f);
        line ("Rm", holdRmsL, holdRmsR, false);
        g.setColour (Theme::textDim);
        g.drawText (zoomed() ? "dBFS  -18" : "dBFS", readout.removeFromTop (14), juce::Justification::centred);
    }

    bool zoomed() const { return proc.apvts.getRawParameterValue (ParamIDs::meterZoom)->load() > 0.5f; }

public:
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (outReadout.contains (e.getPosition())) { holdPkL = holdPkR = holdRmsL = holdRmsR = 0.0f; repaint(); }
    }
    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (meterArea.contains (e.getPosition()) && ! outReadout.contains (e.getPosition()))
            setParamPlain (proc.apvts, ParamIDs::meterZoom, zoomed() ? 0.0f : 1.0f);   // -48 dB <-> -18 dB scale
    }
private:
    juce::Rectangle<int> outReadout;
    float rmsL = 0, rmsR = 0, holdPkL = 0, holdPkR = 0, holdRmsL = 0, holdRmsR = 0;
    RefDeckProcessor& proc;
    juce::Slider faderA, faderB;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attA, attB;
    juce::Rectangle<int> meterArea, faderLabel, monitorLabel;
    juce::ComboBox monitorBox;
    juce::TextButton swapBtn { "Swap" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> monitorAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> swapAtt;
    float peakL = 0, peakR = 0;
};

// ---------------------------------------------------------------------------------------------------------------
// Listening-filter controls, the filter bank (6 slots) and filter-bank presets.
class FilterBar : public juce::Component
{
public:
    FilterBar (RefDeckProcessor& p, AnalyserView& view) : proc (p), analyserView (view)
    {
        onBtn.setClickingTogglesState (true);
        onBtn.setColour (juce::TextButton::buttonOnColourId, Theme::filter.withAlpha (0.6f));
        holdBtn.setClickingTogglesState (true);
        holdBtn.setTooltip ("Keep the filter on after you release the mouse on the graph");
        holdBtn.onClick = [this] { analyserView.filterLatch = holdBtn.getToggleState(); saveUi(); };
        spotBtn.setTooltip ("One-click two-octave filter at the current centre");
        spotBtn.onClick = [this]
        {
            setParamPlain (proc.apvts, ParamIDs::filterType, 0.0f);
            setParamPlain (proc.apvts, ParamIDs::filterWidth, 2.0f);
            setParamPlain (proc.apvts, ParamIDs::filterOn, 1.0f);
            holdBtn.setToggleState (true, juce::sendNotification);
        };
        width.setSliderStyle (juce::Slider::LinearBar);   // compact: drag the box left/right or double-click to type
        width.setTextBoxStyle (juce::Slider::TextBoxLeft, false, 80, 20); // a bar slider draws its text box over the whole bar
        width.setColour (juce::Slider::trackColourId, Theme::filter.withAlpha (0.35f));
        width.setColour (juce::Slider::backgroundColourId, Theme::bg);
        width.setNumDecimalPlacesToDisplay (1);
        width.setTextValueSuffix (" oct");
        width.setTooltip ("Filter width (scroll on the graph to change it)");
        slope.addItemList ({ "12 dB/oct", "24 dB/oct", "36 dB/oct", "48 dB/oct" }, 1);
        typeBox.addItemList ({ "Band", "Low-pass", "High-pass" }, 1);
        typeBox.setTooltip ("Band: hear only a range.  Low-pass: hear everything below.  High-pass: hear everything above");
        presetsBtn.onClick = [this] { presetMenu(); };

        for (auto* c : std::initializer_list<juce::Component*> { &onBtn, &holdBtn, &spotBtn, &typeBox, &width, &slope, &presetsBtn }) addAndMakeVisible (c);
        for (int i = 0; i < kSlots; ++i)
        {
            auto* b = slots.add (new juce::TextButton (juce::String (i + 1)));
            b->setTooltip ("Click: recall this filter.  Right-click / Cmd-click: store the current filter here");
            b->onClick = [this, i] { slotClicked (i); };
            addAndMakeVisible (b);
        }
        onAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (p.apvts, ParamIDs::filterOn, onBtn);
        widthAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (p.apvts, ParamIDs::filterWidth, width);
        slopeAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (p.apvts, ParamIDs::filterSlope, slope);
        typeAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (p.apvts, ParamIDs::filterType, typeBox);

        auto savedBank = proc.uiState.getChildWithName ("FilterBank");
        if (savedBank.isValid()) loadBankTree (savedBank);
        holdBtn.setToggleState ((bool) proc.uiState.getProperty ("filterHold", false), juce::dontSendNotification);
        analyserView.filterLatch = holdBtn.getToggleState();
        updateSlotLabels();
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (Theme::panel); g.fillRoundedRectangle (getLocalBounds().toFloat(), 6);
        g.setColour (Theme::textDim); g.setFont (Theme::font (12.0f, true));
        g.drawText ("LISTEN", titleArea, juce::Justification::centredLeft);
        g.setFont (Theme::font (12.0f));
        g.setColour (Theme::textDim);
        if (bankLabel.getWidth() > 40)
            g.drawFittedText (presetName.isEmpty() ? "BANK" : presetName, bankLabel, juce::Justification::centredRight, 1);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (8, 5);
        const bool narrow = getWidth() < 660;   // small window: Spot also lives on the Playback page
        titleArea = narrow ? juce::Rectangle<int>() : r.removeFromLeft (48);
        onBtn.setBounds (r.removeFromLeft (42).reduced (2, 0));
        holdBtn.setBounds (r.removeFromLeft (48).reduced (2, 0));
        spotBtn.setVisible (! narrow);
        if (! narrow) spotBtn.setBounds (r.removeFromLeft (48).reduced (2, 0));
        r.removeFromLeft (4);
        typeBox.setBounds (r.removeFromLeft (narrow ? 86 : 98).reduced (2, 0));
        r.removeFromLeft (2);
        presetsBtn.setBounds (r.removeFromRight (narrow ? 62 : 70).reduced (2, 0));
        for (int i = kSlots - 1; i >= 0; --i) slots[i]->setBounds (r.removeFromRight (narrow ? 25 : 28).reduced (2, 0));
        r.removeFromRight (4);
        slope.setBounds (r.removeFromRight (narrow ? 84 : 92).reduced (2, 0));
        width.setBounds (r.removeFromLeft (juce::jlimit (70, 140, r.getWidth() - 4)).reduced (2, 2));
        bankLabel = r.reduced (4, 0);
    }

    void tick() { width.setEnabled ((int) proc.apvts.getRawParameterValue (ParamIDs::filterType)->load() == 0); }

    void setHold (bool on) { holdBtn.setToggleState (on, juce::sendNotification); }

private:
    static constexpr int kSlots = 6;
    struct Slot { bool used = false; float freq = 1000, width = 2; int slope = 1; int type = 0; };

    void slotClicked (int i)
    {
        const auto mods = juce::ModifierKeys::getCurrentModifiersRealtime();
        if (mods.isPopupMenu() || mods.isCommandDown() || ! bank[i].used)
        {
            bank[i] = { true, proc.apvts.getRawParameterValue (ParamIDs::filterFreq)->load(),
                        proc.apvts.getRawParameterValue (ParamIDs::filterWidth)->load(),
                        (int) proc.apvts.getRawParameterValue (ParamIDs::filterSlope)->load(),
                        (int) proc.apvts.getRawParameterValue (ParamIDs::filterType)->load() };
            updateSlotLabels();
            saveUi();
            return;
        }
        const bool sameAsCurrent = std::abs (proc.apvts.getRawParameterValue (ParamIDs::filterFreq)->load() - bank[i].freq) < 0.5f
                                   && proc.apvts.getRawParameterValue (ParamIDs::filterOn)->load() > 0.5f;
        if (sameAsCurrent) { setParamPlain (proc.apvts, ParamIDs::filterOn, 0.0f); return; } // click again = bypass
        setParamPlain (proc.apvts, ParamIDs::filterFreq, bank[i].freq);
        setParamPlain (proc.apvts, ParamIDs::filterWidth, bank[i].width);
        setParamPlain (proc.apvts, ParamIDs::filterSlope, (float) bank[i].slope);
        setParamPlain (proc.apvts, ParamIDs::filterType, (float) bank[i].type);
        setParamPlain (proc.apvts, ParamIDs::filterOn, 1.0f);
        holdBtn.setToggleState (true, juce::sendNotification);
    }

    void updateSlotLabels()
    {
        for (int i = 0; i < kSlots; ++i)
        {
            slots[i]->setButtonText (bank[i].used ? juce::String (i + 1) : "+");
            slots[i]->setTooltip (bank[i].used ? Theme::formatHz (bank[i].freq) + ", " + juce::String (bank[i].width, 1) + " oct. Click to listen; Cmd-click to overwrite"
                                               : "Empty: click to store the current filter");
        }
        repaint();
    }

    juce::ValueTree bankTree() const
    {
        juce::ValueTree t ("FilterBank");
        t.setProperty ("name", presetName, nullptr);
        for (int i = 0; i < kSlots; ++i)
        {
            juce::ValueTree s ("Slot");
            s.setProperty ("used", bank[i].used, nullptr);
            s.setProperty ("freq", bank[i].freq, nullptr);
            s.setProperty ("width", bank[i].width, nullptr);
            s.setProperty ("slope", bank[i].slope, nullptr);
            s.setProperty ("type", bank[i].type, nullptr);
            t.appendChild (s, nullptr);
        }
        return t;
    }

    void loadBankTree (const juce::ValueTree& t)
    {
        presetName = t.getProperty ("name").toString();
        for (int i = 0; i < kSlots; ++i)
        {
            auto s = t.getChild (i);
            bank[i] = s.isValid() ? Slot { (bool) s.getProperty ("used"), (float) s.getProperty ("freq", 1000.0f),
                                           (float) s.getProperty ("width", 2.0f), (int) s.getProperty ("slope", 1), (int) s.getProperty ("type", 0) }
                                  : Slot {};
        }
        updateSlotLabels();
    }

    void saveUi()
    {
        proc.uiState.removeChild (proc.uiState.getChildWithName ("FilterBank"), nullptr);
        proc.uiState.appendChild (bankTree(), nullptr);
        proc.uiState.setProperty ("filterHold", holdBtn.getToggleState(), nullptr);
    }

    static juce::File presetRoot()
    {
        auto d = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("RefDeck").getChildFile ("Filter Presets");
        d.createDirectory();
        return d;
    }

    void presetMenu()
    {
        juce::PopupMenu m;
        m.addItem (1, "Save bank as preset...");
        m.addItem (2, "Clear bank");
        m.addItem (3, "Open presets folder");
        m.addSeparator();
        presetFiles.clear();
        std::function<void (juce::PopupMenu&, const juce::File&)> addDir = [&] (juce::PopupMenu& menu, const juce::File& dir)
        {
            auto subs = dir.findChildFiles (juce::File::findDirectories, false);
            subs.sort();
            for (auto& d : subs) { juce::PopupMenu sm; addDir (sm, d); menu.addSubMenu (d.getFileName(), sm); }
            auto files = dir.findChildFiles (juce::File::findFiles, false, "*.refdeckfilters");
            files.sort();
            for (auto& f : files) { presetFiles.add (f); menu.addItem (100 + presetFiles.size() - 1, f.getFileNameWithoutExtension(), true, f.getFileNameWithoutExtension() == presetName); }
        };
        addDir (m, presetRoot());
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&presetsBtn), [this] (int r)
        {
            if (r == 1) savePreset();
            if (r == 2) { for (auto& s : bank) s = {}; presetName.clear(); updateSlotLabels(); saveUi(); }
            if (r == 3) presetRoot().revealToUser();
            if (r >= 100 && r - 100 < presetFiles.size())
            {
                if (auto xml = juce::XmlDocument::parse (presetFiles[r - 100]))
                {
                    loadBankTree (juce::ValueTree::fromXml (*xml));
                    presetName = presetFiles[r - 100].getFileNameWithoutExtension();
                    saveUi(); repaint();
                }
            }
        });
    }

    void savePreset()
    {
        // "Folder/Name" saves into a sub-folder
        chooser = std::make_unique<juce::FileChooser> ("Save filter bank preset", presetRoot().getChildFile (presetName.isEmpty() ? "My Filters" : presetName),
                                                       "*.refdeckfilters");
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                                  | juce::FileBrowserComponent::warnAboutOverwriting,
                              [this] (const juce::FileChooser& fc)
        {
            auto f = fc.getResult();
            if (f == juce::File()) return;
            f = f.withFileExtension ("refdeckfilters");
            presetName = f.getFileNameWithoutExtension();
            if (auto xml = bankTree().createXml()) xml->writeTo (f);
            saveUi(); repaint();
        });
    }

    RefDeckProcessor& proc;
    AnalyserView& analyserView;
    juce::TextButton onBtn { "On" }, holdBtn { "Hold" }, spotBtn { "Spot" }, presetsBtn { "Presets" };
    juce::Slider width;
    juce::ComboBox slope;
    juce::OwnedArray<juce::TextButton> slots;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> onAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> widthAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> slopeAtt, typeAtt;
    juce::ComboBox typeBox;
    std::unique_ptr<juce::FileChooser> chooser;
    Slot bank[kSlots];
    juce::String presetName;
    juce::Array<juce::File> presetFiles;
    juce::Rectangle<int> titleArea, bankLabel;
};
