#pragma once
// Phasing page: track-against-track phase (which tracks cancel, double or stack up), measured from RefDeck Send
// instances on the tracks. In Live, "Add sends to tracks" asks the RefDeck Setup script to place them.

#include <JuceHeader.h>
#include "../PluginProcessor.h"
#include "ReportView.h"
#include "Theme.h"

class PhasingView : public juce::Component
{
public:
    explicit PhasingView (RefDeckProcessor& p) : proc (p)
    {
        for (auto* b : { &addBtn, &removeBtn, &resetBtn, &pauseBtn }) addAndMakeVisible (b);
        for (auto* t : { &skipMutedBtn, &skipEmptyBtn, &groupsBtn }) { addAndMakeVisible (t); t->setToggleState (t != &groupsBtn, juce::dontSendNotification); t->setColour (juce::ToggleButton::textColourId, Theme::text); }
        addAndMakeVisible (viewport);
        viewport.setViewedComponent (&canvas, false);
        viewport.setScrollBarsShown (true, false);
        pauseBtn.setClickingTogglesState (true);
        pauseBtn.setColour (juce::TextButton::buttonOnColourId, Theme::warn.withAlpha (0.55f));
        addBtn.setColour (juce::TextButton::buttonColourId, Theme::loop.withAlpha (0.45f));

        addBtn.setTooltip ("Live only: the RefDeck Setup script puts a RefDeck Send at the end of every track (not on groups, returns or the master)");
        removeBtn.setTooltip ("Live only: removes every RefDeck Send from the set (do this before you archive or share the project)");
        resetBtn.setTooltip ("Throw away the phasing measurements and start again - do this after changing the mix");
        pauseBtn.setTooltip ("Stop adding to the phasing measurements");
        skipMutedBtn.setTooltip ("Don't put sends on tracks that are muted");
        skipEmptyBtn.setTooltip ("Don't put sends on tracks without any clips");
        groupsBtn.setTooltip ("Also put a send on each group track, so the Lanes page can show whole buses (Drums, Mid Bass...). Phasing leaves groups out either way");

        addBtn.onClick = [this] { request ("add"); };
        removeBtn.onClick = [this] { request ("remove"); };
        resetBtn.onClick = [this] { proc.phaseEngine.reset(); message = "Phasing measurements cleared. Play the song again."; tick(); };
        pauseBtn.onClick = [this] { proc.phaseEngine.paused.store (pauseBtn.getToggleState()); tick(); };
        pauseBtn.setToggleState (proc.phaseEngine.paused.load(), juce::dontSendNotification);
        canvas.doc = std::make_shared<refdeck::Document> (instructions());
        tick();
    }

    void setScale (float s) { canvas.scale = s; resized(); }

    void tick()
    {
        auto& e = proc.phaseEngine;
        const auto sends = e.sends();
        int playing = 0; for (auto& s : sends) if (s.sending) ++playing;
        juce::StringArray names; for (auto& s : sends) names.add (s.name.isNotEmpty() ? s.name : "(unnamed)");
        line1 = ! e.busAvailable() ? "The send bus isn't available on this computer."
              : sends.empty() ? "No RefDeck Sends connected yet."
              : juce::String (sends.size()) + (sends.size() == 1 ? " send connected" : " sends connected") + " (" + juce::String (playing) + " sending): " + names.joinIntoString (", ");
        const auto st = e.setupStatus();
        if (e.setupScriptAlive())
            line2 = "Live setup script: connected." + (st.getProperty ("message", "").toString().isNotEmpty() ? " Last action: " + st.getProperty ("message", "").toString() : juce::String());
        else
            line2 = "Live setup script: not running. To place sends automatically, run Install.command again, then in Live open Settings > Link, Tempo & MIDI and choose RefDeckSetup as a Control Surface (input and output: None). Or put RefDeck Send on tracks by hand.";
        if (message.isNotEmpty()) line2 = message + "  " + line2;
        if (sends.size() >= 2)
            if (auto d = e.document(); d != nullptr && d != canvas.doc) { canvas.doc = d; layoutCanvas(); }
        repaint (0, 0, getWidth(), headerH);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (Theme::bg);
        auto r = getLocalBounds().removeFromTop (headerH).reduced (6, 4);
        r.removeFromTop (buttonsH + 6);
        g.setFont (Theme::font (12.5f));
        g.setColour (Theme::text);   g.drawFittedText (line1, r.removeFromTop (20), juce::Justification::centredLeft, 1);
        g.setColour (Theme::textDim); g.drawFittedText (line2, r.removeFromTop (34), juce::Justification::topLeft, 2);
    }

    void resized() override
    {
        auto r = getLocalBounds();
        auto head = r.removeFromTop (headerH).reduced (6, 4);
        auto row = head.removeFromTop (buttonsH);
        addBtn.setBounds (row.removeFromLeft (160)); row.removeFromLeft (6);
        removeBtn.setBounds (row.removeFromLeft (110)); row.removeFromLeft (10);
        skipMutedBtn.setBounds (row.removeFromLeft (150)); row.removeFromLeft (4);
        skipEmptyBtn.setBounds (row.removeFromLeft (150)); row.removeFromLeft (4);
        groupsBtn.setBounds (row.removeFromLeft (130)); row.removeFromLeft (12);
        resetBtn.setBounds (row.removeFromRight (130)); row.removeFromRight (6);
        pauseBtn.setBounds (row.removeFromRight (130));
        viewport.setBounds (r.reduced (6, 2));
        layoutCanvas();
    }

private:
    void request (const juce::String& action)
    {
        proc.phaseEngine.requestSetup (action, skipMutedBtn.getToggleState(), skipEmptyBtn.getToggleState(), groupsBtn.getToggleState());
        message = action == "add" ? "Asked Live to add RefDeck Send to your tracks..." : "Asked Live to remove every RefDeck Send...";
        if (! proc.phaseEngine.setupScriptAlive()) message = "The Live setup script isn't running, so nothing will happen yet.";
        tick();
    }

    void layoutCanvas()
    {
        const int w = juce::jmax (200, viewport.getWidth() - viewport.getScrollBarThickness());
        canvas.setSize (w, juce::jmax (viewport.getHeight(), canvas.measure (w)));
        canvas.repaint();
    }

    static refdeck::Document instructions()
    {
        refdeck::Document d;
        d.title = "Track phasing"; d.title1 ("Track phasing");
        d.para ("The Stereo Correlation page compares the left and right channels of the whole mix. It catches a stereo sound that is out of phase with itself, "
                "but not two centred tracks cancelling each other (kick against sub, two layers of the same snare): left and right drop together, so correlation stays at +1 and you just lose level.");
        d.para ("This page compares your tracks with each other. It needs a RefDeck Send at the end of each track you want to check:");
        d.bullet ("In Live, press Add sends to tracks (the RefDeck Setup script places them; see the line above if it isn't running). In other DAWs, put RefDeck Send last on each track by hand.");
        d.bullet ("Play the song from the start. RefDeck lines the tracks up by song position and measures every pair.");
        d.bullet ("It lists tracks that cancel each other (with the bars and the fix), the same sound on two tracks (offset and polarity), and tracks stacking up their peaks.");
        d.bullet ("Press Remove sends when you're done, before you archive or share the project.");
        return d;
    }

    RefDeckProcessor& proc;
    juce::TextButton addBtn { "Add sends to tracks" }, removeBtn { "Remove sends" }, resetBtn { "Reset analysis" }, pauseBtn { "Pause analysis" };
    juce::ToggleButton skipMutedBtn { "Skip muted tracks" }, skipEmptyBtn { "Skip empty tracks" }, groupsBtn { "Include groups" };
    juce::Viewport viewport;
    ReportCanvas canvas;
    juce::String line1, line2, message;
    static constexpr int headerH = 92, buttonsH = 26;
};
