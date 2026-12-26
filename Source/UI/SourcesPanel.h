#pragma once
// Spectrum page "Sources" overlay: which tracks in the Live set carry the energy in a chosen frequency range.
// Pick a preset (Sub, Mid bass, ... Air) or Cmd-drag across the spectrum; the list ranks the tracks by their share
// of that range, measured from each track's RefDeck Send with its fader applied.

#include "Theme.h"
#include "AnalyserView.h"
#include "../PluginProcessor.h"

class SourcesPanel : public juce::Component
{
public:
    SourcesPanel (RefDeckProcessor& p, AnalyserView& v) : proc (p), view (v)
    {
        const auto& ps = refdeck::sourcePresets();
        for (int i = 0; i < (int) ps.size(); ++i)
        {
            auto* b = presetBtns.add (new juce::TextButton (ps[(size_t) i].name));
            b->setTooltip (Theme::formatHz (ps[(size_t) i].lo) + " - " + Theme::formatHz (ps[(size_t) i].hi));
            b->setClickingTogglesState (false);
            b->setColour (juce::TextButton::buttonOnColourId, Theme::loop.withAlpha (0.55f));
            b->onClick = [this, i] { choosePreset (i); };
            addAndMakeVisible (b);
        }
        windowBox.addItemList ({ "Last 10 s", "Since clear" }, 1);
        windowBox.setSelectedItemIndex (0, juce::dontSendNotification);
        windowBox.setTooltip ("Last 10 s follows the music as it plays; Since clear averages everything played since you pressed Clear");
        windowBox.onChange = [this] { refresh(); };
        levelBox.addItemList ({ "Tracks", "Groups" }, 1);
        levelBox.setSelectedItemIndex (0, juce::dontSendNotification);
        levelBox.setTooltip ("Tracks: every track, groups left out. Groups: groups and the tracks outside any group (needs sends on the groups)");
        levelBox.onChange = [this] { refresh(); };
        hearBtn.setTooltip ("Turn on the listening filter for this range, so you hear what the list is about");
        hearBtn.onClick = [this] { hear(); };
        clearBtn.setTooltip ("Forget what has been measured and start again");
        clearBtn.onClick = [this] { proc.sourceStore.clear(); refresh(); };
        for (auto* c : std::initializer_list<juce::Component*> { &windowBox, &levelBox, &hearBtn, &clearBtn }) addAndMakeVisible (c);
        choosePreset (0);
    }

    float scale = 1.0f;
    std::function<void()> onChange;   // preset or range changed (the editor remembers it)

    int presetIndex() const { return preset; }
    void setRange (double lo, double hi, int presetIdx)
    {
        lo_ = lo; hi_ = hi; preset = presetIdx;
        view.srcLoHz = lo; view.srcHiHz = hi;
        for (int i = 0; i < presetBtns.size(); ++i) presetBtns[i]->setToggleState (i == preset, juce::dontSendNotification);
        refresh();
        view.repaint();
        if (onChange) onChange();
    }
    void choosePreset (int i)
    {
        const auto& ps = refdeck::sourcePresets();
        i = juce::jlimit (0, (int) ps.size() - 1, i);
        setRange (ps[(size_t) i].lo, ps[(size_t) i].hi, i);
    }

    // called by the editor's timer while the panel shows
    void tick() { if (++ticks % 8 == 0) refresh(); }

    void refresh()
    {
        rows = proc.sourceStore.contributions (lo_, hi_, windowBox.getSelectedItemIndex() == 0, levelBox.getSelectedItemIndex() == 1);
        repaint();
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (8);
        r.removeFromTop (rowH() + 2);                        // title
        const int cols = 4, bw = r.getWidth() / cols;
        for (int row = 0; row < 2; ++row)
        {
            auto line = r.removeFromTop (rowH());
            for (int c = 0; c < cols; ++c)
            {
                const int i = row * cols + c;
                if (i < presetBtns.size()) presetBtns[i]->setBounds (line.removeFromLeft (bw).reduced (1, 1));
            }
            r.removeFromTop (2);
        }
        r.removeFromTop (rowH());                            // range text
        auto line = r.removeFromTop (rowH());
        const int w = line.getWidth();
        windowBox.setBounds (line.removeFromLeft ((int) (w * 0.32f)).reduced (1, 1));
        levelBox.setBounds (line.removeFromLeft ((int) (w * 0.26f)).reduced (1, 1));
        hearBtn.setBounds (line.removeFromLeft ((int) (w * 0.22f)).reduced (1, 1));
        clearBtn.setBounds (line.reduced (1, 1));
        listTop = line.getBottom() + 6;
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (Theme::panel);
        g.setColour (Theme::grid); g.drawRect (getLocalBounds(), 1);
        auto r = getLocalBounds().reduced (8);
        g.setColour (Theme::text); g.setFont (Theme::font (14.0f * scale, true));
        g.drawText ("Sources", r.removeFromTop (rowH()), juce::Justification::centredLeft);

        // range line under the presets
        auto rangeLine = juce::Rectangle<int> (r.getX(), presetBtns.getLast()->getBottom() + 2, r.getWidth(), rowH());
        g.setColour (Theme::loop); g.setFont (Theme::font (12.0f * scale, true));
        g.drawText (Theme::formatHz (lo_) + " - " + Theme::formatHz (hi_) + (preset < 0 ? "  (your range)" : ""), rangeLine, juce::Justification::centredLeft);
        g.setColour (Theme::textDim); g.setFont (Theme::font (11.0f * scale));
        g.drawText ("Cmd-drag the graph for your own range", rangeLine, juce::Justification::centredRight);

        auto list = juce::Rectangle<int> (r.getX(), listTop, r.getWidth(), getHeight() - 8 - listTop);
        const auto sends = proc.phaseEngine.sends();
        juce::String empty;
        if (sends.empty()) empty = "No RefDeck Sends connected. Add them on the Phasing page (Add sends to tracks), then play the song.";
        else if (rows.empty()) empty = proc.isHostPlaying() ? "Measuring..." : "Play the song in Live to see which tracks fill this range.";
        if (empty.isNotEmpty())
        {
            g.setColour (Theme::textDim); g.setFont (Theme::font (12.5f * scale));
            g.drawFittedText (empty, list.removeFromTop (rowH() * 3), juce::Justification::topLeft, 3);
            return;
        }

        const int lh = (int) (24 * scale);
        const int maxRows = juce::jmax (1, (list.getHeight() - (int) (44 * scale)) / lh - 1);
        double rest = 0; int restN = 0;
        for (int i = maxRows; i < (int) rows.size(); ++i) { rest += rows[(size_t) i].share; ++restN; }
        const double topShare = rows.empty() ? 1.0 : juce::jmax (1e-9, rows.front().share);
        auto drawRow = [&] (const juce::String& name, double share, const juce::String& right, juce::Colour c, bool dim = false)
        {
            auto line = list.removeFromTop (lh);
            auto bar = line.reduced (0, 3);
            g.setColour (Theme::panelHi); g.fillRoundedRectangle (bar.toFloat(), 3.0f);
            g.setColour (c.withAlpha (0.55f));
            g.fillRoundedRectangle (bar.withWidth ((int) (bar.getWidth() * juce::jlimit (0.0, 1.0, share / topShare))).toFloat(), 3.0f);
            auto txt = bar.reduced (6, 0);
            g.setColour (dim ? Theme::textDim : Theme::text); g.setFont (Theme::font (12.0f * scale));
            g.drawText (right, txt, juce::Justification::centredRight);
            g.drawFittedText (name, txt.withTrimmedRight ((int) (130 * scale)), juce::Justification::centredLeft, 1);
        };
        for (int i = 0; i < juce::jmin (maxRows, (int) rows.size()); ++i)
        {
            const auto& row = rows[(size_t) i];
            const auto nm = juce::String::fromUTF8 (row.name.c_str()) + (row.isGroup ? "  (group)" : "");
            const bool silent = row.levelDb < -120.0;
            const auto pct = juce::String (juce::roundToInt (row.share * 100.0)) + "%";
            const auto right = silent ? juce::String ("silent")
                             : i == 0 ? pct + "   " + juce::String (row.levelDb, 1) + " dB RMS"     // the range's actual level
                                      : pct + "   " + juce::String (row.relDb, 1) + " dB";          // below the top track
            drawRow (nm, row.share, right, i == 0 ? Theme::loop : Theme::streamA, silent);
        }
        if (restN > 0) drawRow (juce::String (restN) + " more tracks", rest, juce::String (juce::roundToInt (rest * 100.0)) + "%", Theme::textDim);

        g.setColour (Theme::textDim); g.setFont (Theme::font (11.0f * scale));
        g.drawFittedText ("Share of the energy in this range, track faders included. Top row: the range's level on that track; the rest: dB below it. Silent: not playing in this range just now.",
                          list.removeFromTop ((int) (44 * scale)), juce::Justification::topLeft, 3);
    }

private:
    RefDeckProcessor& proc;
    AnalyserView& view;
    juce::OwnedArray<juce::TextButton> presetBtns;
    juce::ComboBox windowBox, levelBox;
    juce::TextButton hearBtn { "Hear it" }, clearBtn { "Clear" };
    std::vector<refdeck::SourceStore::Row> rows;
    double lo_ = 20, hi_ = 60;
    int preset = 0, ticks = 0, listTop = 0;

    int rowH() const { return (int) (24 * scale); }

    void hear()
    {
        const double lo = juce::jmax (20.0, lo_), hi = juce::jmin (20000.0, hi_);
        const double width = juce::jlimit (1.0, 10.0, std::log2 (hi / lo));
        setParamPlain (proc.apvts, ParamIDs::filterType, 0.0f);
        setParamPlain (proc.apvts, ParamIDs::filterWidth, (float) width);
        setParamPlain (proc.apvts, ParamIDs::filterFreq, (float) std::sqrt (lo * hi));
        setParamPlain (proc.apvts, ParamIDs::filterOn, 1.0f);
    }
};
