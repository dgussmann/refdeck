#pragma once
#include "Theme.h"
#include "../PluginProcessor.h"

// Alignment window (delay compensation for Sync mode).
// Play the same music on A and B (for example a bounce of your mix loaded as a reference), listen to A - B,
// and change the offset until the difference is as quiet as possible, or let "Find offset" work it out.
class AlignPanel : public juce::Component, private juce::Timer
{
public:
    explicit AlignPanel (RefDeckProcessor& p) : proc (p)
    {
        const char* listenNames[] = { "Normal", "A + B", "A - B (null)" };
        for (int i = 0; i < 3; ++i)
        {
            auto* b = listenBtns.add (new juce::TextButton (listenNames[i]));
            b->setClickingTogglesState (false);
            b->setColour (juce::TextButton::buttonOnColourId, Theme::filter.withAlpha (0.7f));
            b->onClick = [this, i] { proc.alignListen.store (i); updateButtons(); };
            addAndMakeVisible (b);
        }
        const int steps[] = { -100, -10, -1, 1, 10, 100 };
        for (int s : steps)
        {
            auto* b = stepBtns.add (new juce::TextButton ((s > 0 ? "+" : "") + juce::String (s)));
            b->setTooltip ("Move the reference " + juce::String (std::abs (s)) + " sample" + (std::abs (s) == 1 ? "" : "s") + (s > 0 ? " later" : " earlier"));
            b->onClick = [this, s] { proc.setNudgeSamples (proc.getNudgeSamples() + s); refreshField(); };
            addAndMakeVisible (b);
        }
        offsetField.setJustification (juce::Justification::centred);
        offsetField.setInputRestrictions (8, "-0123456789");
        offsetField.setTooltip ("Offset in samples: positive plays the reference later, negative earlier");
        offsetField.onReturnKey = offsetField.onFocusLost = [this] { proc.setNudgeSamples (offsetField.getText().getIntValue()); refreshField(); };
        addAndMakeVisible (offsetField);
        for (auto* b : { &resetBtn, &findBtn, &doneBtn }) addAndMakeVisible (b);
        resetBtn.onClick = [this] { proc.setNudgeSamples (0); refreshField(); };
        findBtn.setColour (juce::TextButton::buttonColourId, Theme::loop.withAlpha (0.55f));
        findBtn.onClick = [this] { find(); };
        doneBtn.onClick = [this] { close(); };
    }

    ~AlignPanel() override { proc.setAlignActive (false); }

    std::function<void()> onClose;

    void open()
    {
        proc.setAlignActive (true);
        proc.alignListen.store (2);
        status = {};
        refreshField();
        updateButtons();
        setVisible (true);
        toFront (true);
        startTimerHz (15);
    }

    void close()
    {
        stopTimer();
        proc.setAlignActive (false);
        setVisible (false);
        if (onClose) onClose();
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colours::black.withAlpha (0.55f));
        g.setColour (Theme::panel);
        g.fillRoundedRectangle (box.toFloat(), 8);
        g.setColour (Theme::grid);
        g.drawRoundedRectangle (box.toFloat(), 8, 1);
        auto r = box.reduced (18, 14);
        g.setColour (Theme::text); g.setFont (Theme::font (17.0f, true));
        g.drawText ("Align the reference (Sync delay compensation)", r.removeFromTop (26), juce::Justification::left);
        g.setColour (Theme::textDim); g.setFont (Theme::font (12.5f));
        g.drawFittedText ("Load a bounce of your mix as a reference, play in Sync mode and Match levels. Then press Find offset, "
                          "or change the offset by hand until A - B is as quiet as possible. The offset is used by every reference in Sync mode.",
                          r.removeFromTop (36), juce::Justification::topLeft, 2);

        g.setColour (Theme::textDim); g.setFont (Theme::font (12.0f));
        g.drawText ("LISTEN", labelListen, juce::Justification::centredLeft);
        auto lo = labelOffset;
        g.drawText ("OFFSET", lo.removeFromTop (16), juce::Justification::bottomLeft);
        g.setFont (Theme::font (10.5f));
        g.drawText ("samples", lo, juce::Justification::topLeft);
        g.setFont (Theme::font (12.0f));
        const double sr = proc.getSampleRateSafe() > 0 ? proc.getSampleRateSafe() : 48000.0;
        g.drawText ("= " + juce::String (proc.getNudgeSamples() * 1000.0 / sr, 2) + " ms", msArea, juce::Justification::centredLeft);

        // null meter: 0 dB (nothing cancels) to -60 dB (near-perfect null)
        g.drawText ("DIFFERENCE (A - B)", labelNull, juce::Justification::centredLeft);
        g.setColour (Theme::bg);
        g.fillRoundedRectangle (meter.toFloat(), 3);
        const bool valid = proc.nullValid.load();
        const float db = proc.nullDepthDb.load();
        if (valid)
        {
            const float frac = juce::jlimit (0.0f, 1.0f, -db / 60.0f);
            g.setColour (db < -30 ? Theme::loop : db < -12 ? Theme::cue : Theme::warn);
            g.fillRoundedRectangle (meter.toFloat().withWidth (meter.getWidth() * frac), 3);
        }
        g.setColour (Theme::text); g.setFont (Theme::font (20.0f, true));
        g.drawText (valid ? juce::String (db, 1) + " dB" : juce::String ("play A and B"), nullValue, juce::Justification::centredLeft);
        g.setColour (Theme::textDim); g.setFont (Theme::font (12.0f));
        g.drawText (! valid ? "Waiting for Ableton to play with a reference loaded"
                    : db < -30 ? "Lined up: the two cancel well"
                    : db < -12 ? "Close: try small steps, or Find offset"
                               : "Not lined up (or A and B are different music)", nullHint, juce::Justification::centredLeft);
        if (status.isNotEmpty())
        {
            g.setColour (statusOk ? Theme::loop : Theme::warn);
            g.drawText (status, statusArea, juce::Justification::centredLeft);
        }
    }

    void resized() override
    {
        box = getLocalBounds().withSizeKeepingCentre (juce::jmin (640, getWidth() - 40), juce::jmin (340, getHeight() - 40));
        auto r = box.reduced (18, 14);
        r.removeFromTop (26 + 36 + 8);
        auto row = r.removeFromTop (30);
        labelListen = row.removeFromLeft (80);
        for (auto* b : listenBtns) { b->setBounds (row.removeFromLeft (120).reduced (2, 0)); }
        r.removeFromTop (10);
        row = r.removeFromTop (30);
        labelOffset = row.removeFromLeft (80);
        for (int i = 0; i < 3; ++i) stepBtns[i]->setBounds (row.removeFromLeft (48).reduced (2, 0));
        offsetField.setBounds (row.removeFromLeft (72).reduced (2, 0));
        for (int i = 3; i < 6; ++i) stepBtns[i]->setBounds (row.removeFromLeft (48).reduced (2, 0));
        resetBtn.setBounds (row.removeFromRight (64).reduced (2, 0));
        msArea = row.reduced (8, 0);
        r.removeFromTop (14);
        row = r.removeFromTop (22);
        labelNull = row;
        row = r.removeFromTop (30);
        nullValue = row.removeFromLeft (150);
        meter = row.reduced (0, 8);
        nullHint = r.removeFromTop (20);
        auto buttons = r.removeFromBottom (30);
        doneBtn.setBounds (buttons.removeFromRight (90));
        findBtn.setBounds (buttons.removeFromLeft (150));
        statusArea = buttons.withTrimmedLeft (10);
    }

    void mouseDown (const juce::MouseEvent& e) override { if (! box.contains (e.getPosition())) close(); }

    // the offset found by cross-correlating the last two seconds of A and B
    void find()
    {
        const auto res = proc.findAlignment();
        const double sr = proc.getSampleRateSafe() > 0 ? proc.getSampleRateSafe() : 48000.0;
        if (! res.found)
        {
            statusOk = false;
            status = res.correlation == 0.0f ? "Play at least half a second of A and B first"
                                             : "No match: are A and B the same music? (similarity " + juce::String (std::abs (res.correlation), 2) + ")";
        }
        else
        {
            proc.setNudgeSamples (proc.getNudgeSamples() - res.lag);
            statusOk = true;
            status = res.lag == 0 ? "Already lined up"
                                  : "Moved the reference " + juce::String (std::abs (res.lag)) + " samples (" + juce::String (std::abs (res.lag) * 1000.0 / sr, 2) + " ms) "
                                    + (res.lag > 0 ? "later" : "earlier");
            if (res.correlation < 0) status << ", and B is polarity-inverted";
        }
        refreshField();
    }

private:
    void timerCallback() override { repaint(); }
    void refreshField() { offsetField.setText (juce::String (proc.getNudgeSamples()), false); repaint(); }
    void updateButtons()
    {
        for (int i = 0; i < listenBtns.size(); ++i) listenBtns[i]->setToggleState (proc.alignListen.load() == i, juce::dontSendNotification);
    }

    RefDeckProcessor& proc;
    juce::OwnedArray<juce::TextButton> listenBtns, stepBtns;
    juce::TextEditor offsetField;
    juce::TextButton resetBtn { "Reset" }, findBtn { "Find offset" }, doneBtn { "Done" };
    juce::Rectangle<int> box, labelListen, labelOffset, labelNull, msArea, meter, nullValue, nullHint, statusArea;
    juce::String status;
    bool statusOk = true;
};
