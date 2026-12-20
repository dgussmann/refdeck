#pragma once
// Lanes page: whole-song loudness and dynamics of the main output and of chosen tracks (from RefDeck Send), on one
// bar ruler. Each lane shows short-term loudness as a filled body coloured by PSR against the target, momentary
// loudness as a lighter top, and the sample-peak envelope as a line: the gap between body and line is the punch.

#include <JuceHeader.h>
#include "../PluginProcessor.h"
#include "Theme.h"

class LanesView : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit LanesView (RefDeckProcessor& p) : proc (p)
    {
        for (auto* b : { &addBtn, &removeBtn, &fitBtn, &followBtn, &recordBtn, &clearBtn }) addAndMakeVisible (b);
        addAndMakeVisible (targetBox);
        followBtn.setClickingTogglesState (true);
        followBtn.setToggleState (true, juce::dontSendNotification);
        recordBtn.setClickingTogglesState (true);
        recordBtn.setToggleState (! proc.phaseEngine.lanesPaused.load(), juce::dontSendNotification);
        for (auto* b : { &followBtn, &recordBtn }) b->setColour (juce::TextButton::buttonOnColourId, Theme::loop.withAlpha (0.55f));

        addBtn.setTooltip ("Add a lane (up to 8)");
        removeBtn.setTooltip ("Remove the bottom lane");
        fitBtn.setTooltip ("Show the whole captured song (double-click a lane does the same)");
        followBtn.setTooltip ("Keep the playhead in view while the song plays");
        recordBtn.setTooltip ("ON: every play-through updates the lanes (playing a section again replaces it). OFF: keep what's there");
        clearBtn.setTooltip ("Throw away everything captured and start again");
        targetBox.setTooltip ("PSR target: the body turns green at or above it, amber just below, red well below. 7-8 suits a loud master that keeps its punch, 5-6 a dense club master");

        for (float t : kTargets) targetBox.addItem ("PSR target " + juce::String (juce::roundToInt (t)), targetBox.getNumItems() + 1);
        targetBox.setSelectedItemIndex (3, juce::dontSendNotification);
        targetBox.onChange = [this] { repaint(); };

        addBtn.onClick = [this] { if (proc.laneSources.size() < kMaxLanes) { proc.laneSources.add (nextUnusedSource()); rebuildLanes(); } };
        removeBtn.onClick = [this] { if (proc.laneSources.size() > 1) { proc.laneSources.remove (proc.laneSources.size() - 1); rebuildLanes(); } };
        fitBtn.onClick = [this] { fit(); };
        recordBtn.onClick = [this] { proc.phaseEngine.lanesPaused.store (! recordBtn.getToggleState()); repaint(); };
        clearBtn.onClick = [this] { proc.clearLanes(); repaint(); };

        if (proc.laneSources.isEmpty()) proc.laneSources.addArray ({ juce::String (refdeck::LaneStore::kMainName), "", "", "" });
        rebuildLanes();
    }

    float psrTarget() const { return kTargets[juce::jmax (0, targetBox.getSelectedItemIndex())]; }
    void setPsrTargetIndex (int i) { targetBox.setSelectedItemIndex (juce::jlimit (0, (int) std::size (kTargets) - 1, i), juce::dontSendNotification); }
    int psrTargetIndex() const { return targetBox.getSelectedItemIndex(); }
    void setScale (float s) { scale = s; resized(); }

    // called by the editor's timer while the page is visible
    void tick()
    {
        refreshSourceMenus();
        const bool playing = proc.isHostPlaying();
        const double ph = proc.getHostTimeSec();
        if (followBtn.getToggleState() && playing && viewLen > 0)
        {
            if (ph < viewStart || ph > viewStart + viewLen * 0.92) viewStart = juce::jmax (0.0, ph - viewLen * 0.1);
        }
        if (! everFitted && proc.laneStore.extentSec() > 8.0 && ! playing) fit();
        if (++statsTick % 6 == 0) updateStats();
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (Theme::bg);
        // status line
        {
            auto r = getLocalBounds().reduced (6, 4);
            r.removeFromTop (buttonsH() + 4);
            g.setFont (Theme::font (12.0f * fontScale()));
            g.setColour (Theme::textDim);
            juce::String s;
            const auto sends = proc.phaseEngine.sends();
            int sending = 0; for (auto& x : sends) sending += x.sending ? 1 : 0;
            const auto ext = proc.laneStore.extentSec();
            s << "Play the song (or a section) with Record on and the lanes fill bar by bar. "
              << (sends.empty() ? juce::String ("No RefDeck Sends connected: only Main can be shown (Phasing page > Add sends to tracks).")
                                : juce::String (sends.size()) + " sends connected, " + juce::String (sending) + " sending.")
              << (ext > 0 ? "  Captured up to bar " + juce::String (barOf (ext), 0) + "." : juce::String());
            g.drawFittedText (s, r.removeFromTop (16), juce::Justification::centredLeft, 1);
        }
        const auto area = graphArea();
        if (area.isEmpty()) return;

        // ruler
        auto ruler = juce::Rectangle<int> (area.getX(), lanesTop(), area.getWidth(), rulerH());
        g.setColour (Theme::panel); g.fillRect (ruler);
        drawRuler (g, ruler, area);

        const float T = psrTarget();
        for (int i = 0; i < lanes.size(); ++i) paintLane (g, i, T);

        // playhead
        const double ph = proc.getHostTimeSec();
        if (ph >= viewStart && ph <= viewStart + viewLen)
        {
            const float x = xFor (ph);
            g.setColour (Theme::cue.withAlpha (0.85f));
            g.drawVerticalLine ((int) x, (float) ruler.getY(), (float) area.getBottom());
        }
        // hover line
        if (hoverX >= area.getX() && hoverX < area.getRight())
        {
            g.setColour (juce::Colours::white.withAlpha (0.35f));
            g.drawVerticalLine (hoverX, (float) ruler.getY(), (float) area.getBottom());
        }
        // legend
        {
            auto r = juce::Rectangle<int> (area.getX(), area.getBottom() + 2, area.getWidth(), legendH() - 2);
            g.setFont (Theme::font (11.0f * fontScale()));
            auto key = [&] (juce::Colour c, const juce::String& t, int w)
            {
                auto k = r.removeFromLeft (w);
                g.setColour (c); g.fillRect (k.removeFromLeft (12).withSizeKeepingCentre (10, 10));
                g.setColour (Theme::textDim); g.drawText (t, k.withTrimmedLeft (4), juce::Justification::centredLeft);
            };
            const auto Ts = juce::String (juce::roundToInt (T));
            key (psrColour (T + 5, T), "PSR " + Ts + "+4: open", 120);
            key (psrColour (T + 1, T), "at target", 90);
            key (psrColour (T - 1, T), "within 2 dB below", 140);
            key (psrColour (T - 3, T), "denser", 80);
            g.setColour (juce::Colours::white.withAlpha (0.8f)); g.fillRect (r.removeFromLeft (16).withSizeKeepingCentre (12, 2));
            g.setColour (Theme::textDim); g.drawText ("sample peak", r.removeFromLeft (90).withTrimmedLeft (4), juce::Justification::centredLeft);
            g.drawText ("Body = short-term loudness (3 s), lighter top = momentary (400 ms). Wheel: zoom, drag: scroll, double-click: whole song",
                        r, juce::Justification::centredRight);
        }
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (6, 4);
        auto row = r.removeFromTop (buttonsH());
        const int w = (int) (92 * fontScale());
        for (auto* b : { &addBtn, &removeBtn }) { b->setBounds (row.removeFromLeft (w * 3 / 4)); row.removeFromLeft (4); }
        row.removeFromLeft (8);
        for (auto* b : { &fitBtn, &followBtn }) { b->setBounds (row.removeFromLeft (w)); row.removeFromLeft (4); }
        row.removeFromLeft (8);
        targetBox.setBounds (row.removeFromLeft ((int) (w * 1.5f)));
        clearBtn.setBounds (row.removeFromRight (w)); row.removeFromRight (4);
        recordBtn.setBounds (row.removeFromRight (w));
        layoutLanes();
    }

    // ---- mouse: zoom, scroll, hover ----
    void mouseMove (const juce::MouseEvent& e) override { hoverX = graphArea().contains (e.getPosition()) ? e.x : -1; repaint(); }
    void mouseExit (const juce::MouseEvent&) override { hoverX = -1; repaint(); }
    void mouseDown (const juce::MouseEvent& e) override { dragStartX = e.x; dragStartView = viewStart; }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (! graphArea().contains (e.getMouseDownPosition())) return;
        viewStart = juce::jmax (0.0, dragStartView - (e.x - dragStartX) * viewLen / juce::jmax (1, graphArea().getWidth()));
        followBtn.setToggleState (false, juce::dontSendNotification);
        hoverX = e.x; repaint();
    }
    void mouseDoubleClick (const juce::MouseEvent& e) override { if (graphArea().contains (e.getPosition())) fit(); }
    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
    {
        const auto area = graphArea();
        if (! area.contains (e.getPosition())) return;
        if (std::abs (w.deltaX) > std::abs (w.deltaY))
            viewStart = juce::jmax (0.0, viewStart - w.deltaX * viewLen * 0.5);
        else
        {
            const double at = timeFor ((float) e.x);
            const double f = std::pow (2.0, -w.deltaY * 2.0);
            viewLen = juce::jlimit (4.0, 3600.0, viewLen * f);
            viewStart = juce::jmax (0.0, at - (e.x - area.getX()) * viewLen / area.getWidth());
        }
        updateStats(); repaint();
    }

private:
    static constexpr float kTargets[] = { 5, 6, 7, 8, 10, 12, 14 };
    static constexpr int kMaxLanes = 8;

    struct LaneUi
    {
        std::unique_ptr<juce::ComboBox> box;
        juce::Rectangle<int> bounds, label, graph;
        refdeck::LaneStats stats;
    };

    float fontScale() const { return juce::jlimit (0.9f, 1.3f, scale); }
    int buttonsH() const { return (int) (26 * fontScale()); }
    int lanesTop() const { return 4 + buttonsH() + 4 + 20; }
    int rulerH() const { return (int) (18 * fontScale()); }
    int legendH() const { return (int) (20 * fontScale()); }
    int labelW() const { return (int) (200 * fontScale()); }
    juce::Rectangle<int> graphArea() const
    {
        auto r = getLocalBounds().reduced (6, 0);
        r.setTop (lanesTop() + rulerH());
        r.setBottom (getHeight() - 4 - legendH());
        r.removeFromLeft (labelW() + 6);
        return r;
    }

    void rebuildLanes()
    {
        lanes.clear();
        for (int i = 0; i < proc.laneSources.size(); ++i)
        {
            auto& l = lanes.emplace_back();
            l.box = std::make_unique<juce::ComboBox>();
            l.box->setTextWhenNothingSelected ("Choose a track...");
            l.box->setTooltip ("What this lane shows: Main (the master output RefDeck sits on) or any track with a RefDeck Send");
            l.box->onChange = [this, i]
            {
                const int id = lanes[(size_t) i].box->getSelectedId();
                if (id > 0 && id <= menuNames.size()) proc.laneSources.set (i, menuNames[id - 1]);
                updateStats(); repaint();
            };
            addAndMakeVisible (*l.box);
        }
        menuKey.clear();
        refreshSourceMenus();
        layoutLanes();
        updateStats();
        repaint();
    }

    void layoutLanes()
    {
        const auto area = graphArea();
        const int n = (int) lanes.size();
        if (n == 0 || area.getHeight() <= 0) return;
        const int gap = 4;
        const int h = (area.getHeight() - gap * (n - 1)) / n;
        for (int i = 0; i < n; ++i)
        {
            auto& l = lanes[(size_t) i];
            l.graph = juce::Rectangle<int> (area.getX(), area.getY() + i * (h + gap), area.getWidth(), h);
            l.label = juce::Rectangle<int> (6, l.graph.getY(), labelW(), h);
            l.box->setBounds (l.label.withHeight (juce::jmin (h, (int) (24 * fontScale()))).reduced (2, 1));
        }
    }

    // every lane's menu: Main, then every track that has a send now or has been captured before
    void refreshSourceMenus()
    {
        juce::StringArray names;
        names.add (refdeck::LaneStore::kMainName);
        juce::StringArray tracks;
        for (auto& i : proc.laneStore.list()) if (! i.isMain) tracks.addIfNotAlreadyThere (juce::String::fromUTF8 (i.name.c_str()));
        for (auto& s : proc.phaseEngine.sends()) if (s.name.isNotEmpty()) tracks.addIfNotAlreadyThere (s.name);
        tracks.sortNatural();
        names.addArray (tracks);
        const auto key = names.joinIntoString ("\n");
        if (key == menuKey) return;
        menuKey = key; menuNames = names;
        for (int i = 0; i < (int) lanes.size(); ++i)
        {
            auto& b = *lanes[(size_t) i].box;
            b.clear (juce::dontSendNotification);
            for (int k = 0; k < names.size(); ++k)
                b.addItem (k == 0 ? juce::String ("Main (master output)") : names[k], k + 1);
            const int idx = names.indexOf (proc.laneSources[i]);
            if (idx >= 0) b.setSelectedId (idx + 1, juce::dontSendNotification);
            else if (proc.laneSources[i].isNotEmpty()) b.setText (proc.laneSources[i] + " (not connected)", juce::dontSendNotification);
        }
    }

    juce::String nextUnusedSource() const
    {
        for (int k = 1; k < menuNames.size(); ++k) if (! proc.laneSources.contains (menuNames[k])) return menuNames[k];
        return {};
    }

    void fit()
    {
        const double ext = proc.laneStore.extentSec();
        viewStart = 0; viewLen = juce::jmax (16.0, ext * 1.02);
        everFitted = ext > 0;
        updateStats(); repaint();
    }

    void updateStats()
    {
        for (int i = 0; i < (int) lanes.size(); ++i)
            lanes[(size_t) i].stats = proc.laneStore.stats (proc.laneSources[i].toStdString(), viewStart, viewStart + viewLen, psrTarget());
    }

    // ---- drawing ----
    static constexpr float kTopDb = 3.0f, kBottomDb = -36.0f;

    static juce::Colour psrColour (float psr, float T)
    {
        if (psr >= T + 4) return juce::Colour (0xff4a90e2);       // open
        if (psr >= T)     return juce::Colour (0xff3ccf91);       // at target
        if (psr >= T - 2) return juce::Colour (0xffe0b040);       // a little dense
        return juce::Colour (0xffff5a5a);                         // dense
    }

    void paintLane (juce::Graphics& g, int i, float T)
    {
        auto& l = lanes[(size_t) i];
        const auto gr = l.graph;
        const auto name = proc.laneSources[i];
        g.setColour (Theme::panel); g.fillRect (gr);
        g.setColour (Theme::panel.brighter (0.03f)); g.fillRect (l.label);

        auto yFor = [&] (float db) { return gr.getY() + (kTopDb - juce::jlimit (kBottomDb, kTopDb, db)) / (kTopDb - kBottomDb) * gr.getHeight(); };
        // grid
        g.setFont (Theme::font (10.0f * fontScale()));
        for (float db : { 0.0f, -6.0f, -12.0f, -18.0f, -24.0f, -30.0f })
        {
            const float y = yFor (db);
            if (y < gr.getY() + 6 || y > gr.getBottom() - 4) continue;
            g.setColour (db == 0.0f ? Theme::grid.brighter (0.35f) : Theme::grid);
            g.drawHorizontalLine ((int) y, (float) gr.getX(), (float) gr.getRight());
            g.setColour (Theme::textDim.withAlpha (0.7f));
            g.drawText (juce::String ((int) db), gr.getRight() - 26, (int) y - 7, 24, 12, juce::Justification::centredRight);
        }
        // bar lines
        g.setColour (Theme::grid.withAlpha (0.6f));
        for (auto x : barLineXs) g.drawVerticalLine (x, (float) gr.getY(), (float) gr.getBottom());

        if (name.isEmpty())
        {
            g.setColour (Theme::textDim); g.setFont (Theme::font (12.0f * fontScale()));
            g.drawText ("Choose a track for this lane", gr, juce::Justification::centred);
        }
        else
        {
            const auto cols = proc.laneStore.columns (name.toStdString(), viewStart, viewStart + viewLen, gr.getWidth());
            const float bottom = (float) gr.getBottom();
            juce::Path peak; bool penDown = false;
            for (int x = 0; x < (int) cols.size(); ++x)
            {
                const auto& c = cols[(size_t) x];
                const float px = (float) (gr.getX() + x);
                if (! c.valid) { penDown = false; continue; }
                const auto col = psrColour (c.psr, T);
                const float yS = yFor (c.shortTerm), yM = yFor (c.momentary);
                g.setColour (col.withAlpha (0.28f));
                if (yM < yS) g.fillRect (px, yM, 1.0f, yS - yM);
                g.setColour (col.withAlpha (0.8f));
                g.fillRect (px, yS, 1.0f, bottom - yS);
                const float yP = yFor (c.peakDb);
                if (! penDown) { peak.startNewSubPath (px, yP); penDown = true; } else peak.lineTo (px, yP);
            }
            g.setColour (juce::Colours::white.withAlpha (0.85f));
            g.strokePath (peak, juce::PathStrokeType (1.2f));
            bool any = false; for (auto& c : cols) any = any || c.valid;
            if (! any)
            {
                g.setColour (Theme::textDim); g.setFont (Theme::font (12.0f * fontScale()));
                g.drawText (proc.laneStore.extentSec() > 0 ? "Nothing captured for this track in this part of the song" : "Play the song to fill this lane",
                            gr, juce::Justification::centred);
            }
            // hover readout
            if (hoverX >= gr.getX() && hoverX < gr.getRight() && any)
            {
                const double t = timeFor ((float) hoverX);
                const auto c1 = proc.laneStore.columns (name.toStdString(), t - 0.05, t + 0.05, 1);
                if (! c1.empty() && c1[0].valid)
                {
                    const auto& c = c1[0];
                    juce::String s;
                    s << "Bar " << juce::String (barOf (t), 1) << "   S " << Theme::formatLufs (c.shortTerm) << "  M " << Theme::formatLufs (c.momentary)
                      << " LUFS   peak " << Theme::formatDb (c.peakDb) << "   PSR " << juce::String (c.psr, 1)
                      << "   sub " << juce::roundToInt (c.bandShare[0] * 100) << "%";
                    g.setFont (Theme::font (11.0f * fontScale()));
                    const int tw = juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), s) + 12;
                    auto box = juce::Rectangle<int> (hoverX + 8, gr.getY() + 3, tw, 16);
                    if (box.getRight() > gr.getRight()) box.setX (hoverX - 8 - tw);
                    g.setColour (Theme::bg.withAlpha (0.88f)); g.fillRoundedRectangle (box.toFloat(), 3.0f);
                    g.setColour (Theme::text); g.drawText (s, box, juce::Justification::centred);
                }
            }
        }
        // label: stats for what's on screen
        auto lr = l.label.reduced (6, 0);
        lr.removeFromTop (juce::jmin (l.label.getHeight(), (int) (26 * fontScale())));
        g.setFont (Theme::font (11.5f * fontScale()));
        const auto& s = l.stats;
        if (s.valid && lr.getHeight() > 12)
        {
            const int lh = (int) (15 * fontScale());
            auto line = [&] (const juce::String& a, juce::Colour c = Theme::text) { if (lr.getHeight() >= lh) { g.setColour (c); g.drawText (a, lr.removeFromTop (lh), juce::Justification::centredLeft); } };
            line ("Loudness " + Theme::formatLufs (s.loudness) + "  (max S " + Theme::formatLufs (s.maxShortTerm) + ")");
            line ("Peak " + Theme::formatDb (s.peakDb) + " dBFS   crest " + juce::String (s.crest, 1) + " dB");
            line ("PSR " + juce::String (s.psrMedian, 1) + " typical, " + juce::String (s.psrMin, 1) + " lowest", psrColour (s.psrMedian, T));
            line (juce::String (juce::roundToInt (s.pctAtTarget)) + "% of the time at PSR " + juce::String (juce::roundToInt (T)) + " or above", Theme::textDim);
            line ("Sub " + juce::String (juce::roundToInt (s.bandShare[0] * 100)) + "%  low " + juce::String (juce::roundToInt (s.bandShare[1] * 100))
                  + "%  mid " + juce::String (juce::roundToInt (s.bandShare[2] * 100)) + "%  high " + juce::String (juce::roundToInt (s.bandShare[3] * 100)) + "%", Theme::textDim);
        }
        else if (name.isNotEmpty() && lr.getHeight() > 12)
        {
            g.setColour (Theme::textDim);
            g.drawFittedText ("Nothing captured in view", lr.removeFromTop ((int) (15 * fontScale())), juce::Justification::centredLeft, 1);
        }
    }

    // ---- time axis ----
    double secPerBar() const
    {
        const double bpm = proc.getHostBpm();
        return bpm > 1 ? 60.0 / bpm * refdeck::quartersPerBeat (proc.getTimeSigDen()) * juce::jmax (1, proc.getTimeSigNum()) : 2.0;
    }
    double barOf (double sec) const { return 1.0 + sec / secPerBar(); }
    float xFor (double t) const { const auto a = graphArea(); return (float) (a.getX() + (t - viewStart) / viewLen * a.getWidth()); }
    double timeFor (float x) const { const auto a = graphArea(); return viewStart + (x - a.getX()) / juce::jmax (1, a.getWidth()) * viewLen; }

    void drawRuler (juce::Graphics& g, juce::Rectangle<int> ruler, juce::Rectangle<int> area)
    {
        barLineXs.clear();
        const double spb = secPerBar();
        const double pxPerBar = area.getWidth() / viewLen * spb;
        int step = 1;
        for (int s : { 1, 2, 4, 8, 16, 32, 64 }) { step = s; if (pxPerBar * s >= 44) break; }
        g.setFont (Theme::font (11.0f * fontScale()));
        const int first = (int) std::floor (viewStart / spb / step) * step;
        for (int b = first; ; b += step)
        {
            const double t = b * spb;
            if (t > viewStart + viewLen) break;
            if (t < viewStart) continue;
            const int x = (int) xFor (t);
            barLineXs.push_back (x);
            g.setColour (Theme::grid.brighter (0.4f)); g.drawVerticalLine (x, (float) ruler.getY() + 6, (float) ruler.getBottom());
            g.setColour (Theme::textDim); g.drawText (juce::String (b + 1), x + 3, ruler.getY(), 40, ruler.getHeight(), juce::Justification::centredLeft);
        }
    }

    RefDeckProcessor& proc;
    juce::TextButton addBtn { "+ Lane" }, removeBtn { "- Lane" }, fitBtn { "Whole song" }, followBtn { "Follow" }, recordBtn { "Record" }, clearBtn { "Clear" };
    juce::ComboBox targetBox;
    std::vector<LaneUi> lanes;
    juce::StringArray menuNames;
    juce::String menuKey;
    std::vector<int> barLineXs;
    double viewStart = 0, viewLen = 120, dragStartView = 0;
    int dragStartX = 0, hoverX = -1, statsTick = 0;
    bool everFitted = false;
    float scale = 1.0f;
};
