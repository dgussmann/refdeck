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
        for (auto* b : { &addBtn, &removeBtn, &fitBtn, &followBtn, &recordBtn, &clearBtn, &levelBtn, &beforeBtn }) addAndMakeVisible (b);
        beforeBtn.setTooltip ("Keep a copy of what's captured now as 'before'. Make a change, play the same part again, and every lane shows the before as a faint line "
                              "and lists what changed (loudness, peak, PSR, crest). Click again to drop the before");
        beforeBtn.onClick = [this]
        {
            if (proc.laneStore.hasSnapshot()) proc.laneStore.clearSnapshot(); else proc.laneStore.snapshot();
            updateBeforeLabel(); updateStats(); repaint();
        };
        updateBeforeLabel();
        levelBtn.setTooltip ("Contribution / Body / Peaks lanes: Tracks = every track (groups left out). Buses = group tracks and top-level tracks "
                             "(needs sends on the groups: Phasing page > Include groups, and the RefDeckSetup script running so RefDeck knows which tracks are groups)");
        levelBtn.onClick = [this] { busLevel = ! busLevel; levelBtn.setButtonText (busLevel ? "Level: Buses" : "Level: Tracks"); updateStats(); repaint(); };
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
        if (++refTick % 20 == 1) { proc.requestReferenceLanes(); updateBeforeLabel(); }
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

        // selection
        if (hasSelection() || selecting)
        {
            const double a = juce::jmin (selStart, selEnd), b = juce::jmax (selStart, selEnd);
            const float x0 = juce::jlimit ((float) area.getX(), (float) area.getRight(), xFor (a)), x1 = juce::jlimit ((float) area.getX(), (float) area.getRight(), xFor (b));
            g.setColour (Theme::filter.withAlpha (0.13f)); g.fillRect (x0, (float) ruler.getY(), x1 - x0, (float) (area.getBottom() - ruler.getY()));
            g.setColour (Theme::filter.withAlpha (0.7f));
            g.drawVerticalLine ((int) x0, (float) ruler.getY(), (float) area.getBottom());
            g.drawVerticalLine ((int) x1, (float) ruler.getY(), (float) area.getBottom());
            g.setFont (Theme::font (11.0f * fontScale()));
            g.drawText ("Bars " + juce::String (barOf (a), 1) + " - " + juce::String (barOf (b), 1), (int) x0 + 4, ruler.getY(), 160, ruler.getHeight(), juce::Justification::centredLeft);
        }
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
            if (proc.laneStore.hasSnapshot())
            {
                g.setColour (Theme::filter); g.fillRect (r.removeFromLeft (16).withSizeKeepingCentre (12, 2));
                g.setColour (Theme::textDim); g.drawText ("before", r.removeFromLeft (56).withTrimmedLeft (4), juce::Justification::centredLeft);
            }
            g.drawText ("Drag the bar ruler down/up to zoom, sideways to scroll; double-click it for the whole song. Shift-drag: select a stretch",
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
        clearBtn.setBounds (row.removeFromRight (w * 3 / 4)); row.removeFromRight (4);
        recordBtn.setBounds (row.removeFromRight (w * 3 / 4)); row.removeFromRight (4);
        beforeBtn.setBounds (row.removeFromRight (w * 5 / 4));
        layoutLanes();
    }

    // ---- mouse: zoom, scroll, hover ----
    void mouseMove (const juce::MouseEvent& e) override
    {
        hoverX = graphArea().contains (e.getPosition()) ? e.x : -1;
        // the ruler zooms like Live's: drag down to zoom in, up to zoom out, sideways to scroll
        setMouseCursor (rulerArea().contains (e.getPosition()) ? juce::MouseCursor::UpDownLeftRightResizeCursor : juce::MouseCursor::NormalCursor);
        repaint();
    }
    void mouseExit (const juce::MouseEvent&) override { hoverX = -1; repaint(); }
    void mouseDown (const juce::MouseEvent& e) override
    {
        dragStartX = e.x; dragStartY = e.y; dragStartView = viewStart; dragStartLen = viewLen;
        rulerDrag = rulerArea().contains (e.getPosition());
        if (rulerDrag) { dragAnchor = timeFor ((float) e.x); selecting = false; return; }
        selecting = e.mods.isShiftDown() && graphArea().contains (e.getPosition());
        if (selecting) { selStart = selEnd = timeFor ((float) e.x); }
    }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (rulerDrag) { rulerDrag = false; updateStats(); repaint(); return; }
        if (selecting)
        {
            selecting = false;
            if (selEnd < selStart) std::swap (selStart, selEnd);
            if (selEnd - selStart < 0.5) selStart = selEnd = -1;
            updateStats(); repaint();
        }
        else if (e.getDistanceFromDragStart() < 3 && graphArea().contains (e.getPosition()) && hasSelection())
        {
            selStart = selEnd = -1; updateStats(); repaint();
        }
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (rulerDrag)
        {
            // down = zoom in (fewer bars), up = zoom out (more bars), keeping the bar under the mouse in place; sideways scrolls
            const auto area = graphArea();
            const double f = std::pow (2.0, (dragStartY - e.y) / 60.0);   // 60 px = twice / half as many bars
            viewLen = juce::jlimit (minViewSec(), 3600.0, dragStartLen * f);
            viewStart = juce::jmax (0.0, dragAnchor - ((double) e.x - area.getX()) * viewLen / juce::jmax (1, area.getWidth()));
            followBtn.setToggleState (false, juce::dontSendNotification);
            repaint();
            return;
        }
        if (! graphArea().contains (e.getMouseDownPosition())) return;
        if (selecting) { selEnd = juce::jlimit (0.0, 3600.0, timeFor ((float) e.x)); hoverX = e.x; repaint(); return; }
        viewStart = juce::jmax (0.0, dragStartView - (e.x - dragStartX) * viewLen / juce::jmax (1, graphArea().getWidth()));
        followBtn.setToggleState (false, juce::dontSendNotification);
        hoverX = e.x; repaint();
    }
    void mouseDoubleClick (const juce::MouseEvent& e) override { if (graphArea().contains (e.getPosition()) || rulerArea().contains (e.getPosition())) fit(); }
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
            viewLen = juce::jlimit (minViewSec(), 3600.0, viewLen * f);
            viewStart = juce::jmax (0.0, at - (e.x - area.getX()) * viewLen / area.getWidth());
        }
        updateStats(); repaint();
    }

private:
    static constexpr float kTargets[] = { 5, 6, 7, 8, 10, 12, 14 };
    static constexpr int kMaxLanes = 8;
    static constexpr const char* kContribution = "#contribution";
    static constexpr const char* kBody = "#body";
    static constexpr const char* kPeaks = "#peaks";
    static bool isBreakdown (const juce::String& n) { return n == kContribution || n == kBody || n == kPeaks; }
    static bool isRef (const juce::String& n) { return n.startsWith ("Ref: "); }
    static refdeck::LaneBreakdownMode modeOf (const juce::String& n)
    {
        return n == kBody ? refdeck::LaneBreakdownMode::Body : n == kPeaks ? refdeck::LaneBreakdownMode::Peaks : refdeck::LaneBreakdownMode::Contribution;
    }
    static juce::String displayName (const juce::String& n)
    {
        if (n == refdeck::LaneStore::kMainName) return "Main (master output)";
        if (n == kContribution) return "Contribution: who makes the loudness";
        if (n == kBody) return "Body: who fills between the hits";
        if (n == kPeaks) return "Peaks: who hits the top";
        return n;
    }
    static juce::Colour paletteColour (int rank)
    {
        static const juce::uint32 c[] = { 0xff4a90e2, 0xffff8a2a, 0xff3ccf91, 0xffb57bff, 0xffffd23f, 0xffff5a8a, 0xff40d0e0 };
        return rank >= 0 && rank < 7 ? juce::Colour (c[rank]) : juce::Colour (0xff5a6070);
    }
    bool hasSelection() const { return selEnd > selStart && selStart >= 0; }
    void updateBeforeLabel()
    {
        const bool has = proc.laneStore.hasSnapshot();
        beforeBtn.setButtonText (has ? "Drop before" : "Mark before");
        beforeBtn.setColour (juce::TextButton::buttonColourId, has ? Theme::filter.withAlpha (0.45f) : Theme::panelHi);
    }
    double rangeStart() const { return hasSelection() ? selStart : viewStart; }
    double rangeEnd() const { return hasSelection() ? selEnd : viewStart + viewLen; }
    refdeck::LaneLevel level() const { return busLevel ? refdeck::LaneLevel::Buses : refdeck::LaneLevel::Tracks; }

    struct LaneUi
    {
        std::unique_ptr<juce::ComboBox> box;
        juce::Rectangle<int> bounds, label, graph;
        refdeck::LaneStats stats, refBest, before, pre;   // before: the marked copy; pre: the track's Pre send      // refBest: the reference's loudest stretch as long as the range
        double refBestAt = -1;
        refdeck::LaneBreakdown totals;          // breakdown lanes: shares over the range
        std::vector<int> rank;                  // breakdown lanes: palette rank per participant (-1 = Others)
    };

    float fontScale() const { return juce::jlimit (0.9f, 1.3f, scale); }
    int buttonsH() const { return (int) (26 * fontScale()); }
    int lanesTop() const { return 4 + buttonsH() + 4 + 20; }
    int rulerH() const { return (int) (22 * fontScale()); }
    juce::Rectangle<int> rulerArea() const { const auto a = graphArea(); return { a.getX(), lanesTop(), a.getWidth(), rulerH() }; }
    double minViewSec() const { return juce::jmax (2.0, secPerBar()); }   // at least one bar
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

    // every lane's menu: Main and the breakdowns, references, then this set's groups and tracks in Live's order
    // (groups first, marked), then anything captured earlier that isn't in the set any more
    static juce::String baseTrackName (const juce::String& n)
    {
        auto b = n.endsWith (" [pre]") ? n.dropLastCharacters (6) : n;
        // "Name (2)" is the second track with that name
        if (b.endsWithChar (')'))
        {
            const int open = b.lastIndexOf (" (");
            if (open > 0 && b.substring (open + 2, b.length() - 1).containsOnly ("0123456789")) b = b.substring (0, open);
        }
        return b;
    }
    void refreshSourceMenus()
    {
        juce::StringArray names;
        names.add (refdeck::LaneStore::kMainName);
        names.addArray ({ kContribution, kBody, kPeaks });
        for (auto& t : proc.getTracksSnapshot()) names.addIfNotAlreadyThere (RefDeckProcessor::refLaneName (*t));
        juce::StringArray tracks;
        for (auto& i : proc.laneStore.list()) if (! i.isMain && ! i.isRef) tracks.addIfNotAlreadyThere (juce::String::fromUTF8 (i.name.c_str()));
        for (auto& s : proc.phaseEngine.sends()) if (s.name.isNotEmpty()) tracks.addIfNotAlreadyThere (s.name);

        // Live's track order and which tracks are groups, from the RefDeckSetup script
        std::map<juce::String, int> order;
        std::set<juce::String> groupNames;
        const auto st = proc.phaseEngine.setupStatus();
        if (auto* arr = st.getProperty ("tracks", {}).getArray())
            for (int k = 0; k < arr->size(); ++k)
            {
                const auto nm = (*arr)[k].getProperty ("name", "").toString();
                if (order.count (nm) == 0) order[nm] = k;
                if ((bool) (*arr)[k].getProperty ("isGroup", false)) groupNames.insert (nm);
            }
        for (auto& i : proc.laneStore.list()) if (i.isGroup) groupNames.insert (baseTrackName (juce::String::fromUTF8 (i.name.c_str())));

        juce::StringArray groups, inSet, older;
        for (auto& t : tracks)
        {
            const auto b = baseTrackName (t);
            if (groupNames.count (b) != 0 && (order.empty() || order.count (b) != 0)) groups.add (t);
            else if (order.count (b) != 0) inSet.add (t);
            else older.add (t);
        }
        auto byLive = [&] (juce::StringArray& a)
        {
            std::stable_sort (a.begin(), a.end(), [&] (const juce::String& x, const juce::String& y)
            {
                const auto bx = baseTrackName (x), by = baseTrackName (y);
                const int ox = order.count (bx) ? order[bx] : std::numeric_limits<int>::max(), oy = order.count (by) ? order[by] : std::numeric_limits<int>::max();
                if (ox != oy) return ox < oy;
                return x.compareNatural (y) < 0;   // the same track: plain before [pre], "Name" before "Name (2)"
            });
        };
        byLive (groups); byLive (inSet); older.sortNatural();

        std::vector<int> breaks { 1, 4, names.size() };     // separators before these menu positions
        names.addArray (groups);
        breaks.push_back (names.size());
        names.addArray (inSet);
        breaks.push_back (names.size());
        names.addArray (older);
        menuGroups = groupNames;

        const auto key = names.joinIntoString ("\n") + "|" + juce::String (groups.size()) + "|" + juce::String (inSet.size());
        if (key == menuKey) return;
        menuKey = key; menuNames = names;
        for (int i = 0; i < (int) lanes.size(); ++i)
        {
            auto& b = *lanes[(size_t) i].box;
            b.clear (juce::dontSendNotification);
            int prevBreak = -1;
            for (int k = 0; k < names.size(); ++k)
            {
                for (int br : breaks) if (br == k && k > 0 && k < names.size() && br != prevBreak) { b.addSeparator(); prevBreak = br; }
                if (k == names.size() - older.size() && older.size() > 0) b.addSectionHeading ("Captured earlier (not in this set)");
                else if (k == names.size() - older.size() - inSet.size() - groups.size() && groups.size() > 0) b.addSectionHeading ("Groups");
                else if (k == names.size() - older.size() - inSet.size() && inSet.size() > 0) b.addSectionHeading ("Tracks (Live's order)");
                b.addItem (menuLabel (names[k]), k + 1);
            }
            const int idx = names.indexOf (proc.laneSources[i]);
            if (idx >= 0) b.setSelectedId (idx + 1, juce::dontSendNotification);
            else if (proc.laneSources[i].isNotEmpty()) b.setText (proc.laneSources[i] + " (not connected)", juce::dontSendNotification);
        }
    }
    juce::String menuLabel (const juce::String& n) const
    {
        const auto d = displayName (n);
        const auto label = menuGroups.count (baseTrackName (n)) != 0 ? d + "  (group)" : d;
        for (auto& i : proc.laneStore.list()) if (i.muted && juce::String::fromUTF8 (i.name.c_str()) == n) return label + "  (muted)";
        return label;
    }

    juce::String nextUnusedSource() const
    {
        for (int k = 1; k < menuNames.size(); ++k) if (! isBreakdown (menuNames[k]) && ! isRef (menuNames[k]) && ! proc.laneSources.contains (menuNames[k])) return menuNames[k];
        return {};
    }

    void fit()
    {
        const double ext = proc.laneStore.contentExtentSec();   // ignores stray frames far past the song
        viewStart = 0; viewLen = juce::jmax (16.0, ext * 1.02);
        everFitted = ext > 0;
        updateStats(); repaint();
    }

    void updateStats()
    {
        const double a = rangeStart(), b = rangeEnd();
        for (int i = 0; i < (int) lanes.size(); ++i)
        {
            auto& l = lanes[(size_t) i];
            const auto src = proc.laneSources[i];
            l.refBestAt = -1;
            if (isBreakdown (src))
            {
                l.totals = proc.laneStore.breakdown (a, b, 1, modeOf (src), level());
                // palette by share over the range, top 7 named, the rest are Others
                std::vector<int> order (l.totals.names.size());
                for (size_t k = 0; k < order.size(); ++k) order[k] = (int) k;
                std::sort (order.begin(), order.end(), [&] (int x, int y) { return l.totals.total[(size_t) x] > l.totals.total[(size_t) y]; });
                l.rank.assign (order.size(), -1);
                for (size_t r = 0; r < order.size() && r < 7; ++r) if (l.totals.total[(size_t) order[r]] > 0.005f) l.rank[(size_t) order[r]] = (int) r;
                continue;
            }
            double off = 0;
            if (isRef (src)) if (auto t = proc.findTrackForLane (src)) off = proc.refLaneOffset (*t);
            l.stats = proc.laneStore.stats (src.toStdString(), a + off, b + off, psrTarget());
            l.before = proc.laneStore.statsBefore (src.toStdString(), a, b, psrTarget());
            l.pre = src.endsWith (" [pre]") ? refdeck::LaneStats() : proc.laneStore.stats ((src + " [pre]").toStdString(), a, b, psrTarget());
            if (isRef (src))
            {
                l.refBestAt = proc.laneStore.loudestStretch (src.toStdString(), b - a);
                if (l.refBestAt >= 0) l.refBest = proc.laneStore.stats (src.toStdString(), l.refBestAt, l.refBestAt + (b - a), psrTarget());
            }
        }
        mainStats = proc.laneStore.stats (refdeck::LaneStore::kMainName, a, b, psrTarget());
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
        if (isBreakdown (proc.laneSources[i])) { paintBreakdownLane (g, i); return; }
        auto& l = lanes[(size_t) i];
        const auto gr = l.graph;
        const auto name = proc.laneSources[i];
        double off = 0;
        if (isRef (name)) if (auto t = proc.findTrackForLane (name)) off = proc.refLaneOffset (*t);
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
            const auto cols = proc.laneStore.columns (name.toStdString(), viewStart + off, viewStart + viewLen + off, gr.getWidth());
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
            if (! isRef (name) && proc.laneStore.hasSnapshot())
            {
                const auto bc = proc.laneStore.columnsBefore (name.toStdString(), viewStart, viewStart + viewLen, gr.getWidth());
                juce::Path bs, bp; bool d1 = false, d2 = false;
                for (int x = 0; x < (int) bc.size(); ++x)
                {
                    const auto& c = bc[(size_t) x];
                    const float px = (float) (gr.getX() + x);
                    if (! c.valid) { d1 = d2 = false; continue; }
                    const float ys = yFor (c.shortTerm), yp = yFor (c.peakDb);
                    if (! d1) { bs.startNewSubPath (px, ys); d1 = true; } else bs.lineTo (px, ys);
                    if (! d2) { bp.startNewSubPath (px, yp); d2 = true; } else bp.lineTo (px, yp);
                }
                g.setColour (Theme::filter.withAlpha (0.95f)); g.strokePath (bs, juce::PathStrokeType (1.6f));
                g.setColour (Theme::filter.withAlpha (0.55f)); g.strokePath (bp, juce::PathStrokeType (1.0f));
            }
            bool any = false; for (auto& c : cols) any = any || c.valid;
            if (! any)
            {
                g.setColour (Theme::textDim); g.setFont (Theme::font (12.0f * fontScale()));
                g.drawText (isRef (name) ? (proc.laneStore.has (name.toStdString()) ? "The reference doesn't reach this part of the song (as Sync mode lines it up)" : "Measuring the reference...")
                            : proc.laneStore.extentSec() > 0 ? "Nothing captured for this track in this part of the song" : "Play the song to fill this lane",
                            gr, juce::Justification::centred);
            }
            // hover readout
            if (hoverX >= gr.getX() && hoverX < gr.getRight() && any)
            {
                const double t = timeFor ((float) hoverX);
                const auto c1 = proc.laneStore.columns (name.toStdString(), t - 0.05 + off, t + 0.05 + off, 1);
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
            if (l.before.valid)
                line ("vs before: " + signedDb (s.loudness - l.before.loudness) + " LU, peak " + signedDb (s.peakDb - l.before.peakDb)
                      + ", PSR " + signedDb (s.psrMedian - l.before.psrMedian), Theme::filter);
            if (l.pre.valid)
                line ("chain: peak " + signedDb (s.peakDb - l.pre.peakDb) + ", loudness " + signedDb (s.loudness - l.pre.loudness)
                      + ", PSR " + signedDb (s.psrMedian - l.pre.psrMedian), Theme::cue);
            if (isRef (name) && mainStats.valid)
                line ("vs Main: " + signedDb (s.loudness - mainStats.loudness) + " LU, PSR " + signedDb (s.psrMedian - mainStats.psrMedian), Theme::streamB);
            if (isRef (name) && l.refBestAt >= 0 && l.refBest.valid && hasSelection())
            {
                line ("Their loudest " + juce::String (rangeEnd() - rangeStart(), 0) + " s (at " + Theme::formatTime (l.refBestAt) + "):", Theme::streamB);
                line ("  " + Theme::formatLufs (l.refBest.loudness) + " LUFS, PSR " + juce::String (l.refBest.psrMedian, 1) + ", "
                      + juce::String (juce::roundToInt (l.refBest.pctAtTarget)) + "% at target", Theme::streamB);
                if (mainStats.valid)
                    line ("  your selection " + signedDb (mainStats.loudness - l.refBest.loudness) + " LU, PSR " + signedDb (mainStats.psrMedian - l.refBest.psrMedian), Theme::streamB);
            }
            line ("Sub " + juce::String (juce::roundToInt (s.bandShare[0] * 100)) + "%  low " + juce::String (juce::roundToInt (s.bandShare[1] * 100))
                  + "%  mid " + juce::String (juce::roundToInt (s.bandShare[2] * 100)) + "%  high " + juce::String (juce::roundToInt (s.bandShare[3] * 100)) + "%", Theme::textDim);
        }
        else if (name.isNotEmpty() && lr.getHeight() > 12)
        {
            g.setColour (Theme::textDim);
            g.drawFittedText (hasSelection() ? "Nothing captured in the selection" : "Nothing captured in view", lr.removeFromTop ((int) (15 * fontScale())), juce::Justification::centredLeft, 1);
        }
    }

    static juce::String signedDb (float v) { return (v >= 0 ? "+" : "") + juce::String (v, 1); }

    // stacked shares per column: Contribution (all the time), Body (between the main output's hits), Peaks (the hits)
    void paintBreakdownLane (juce::Graphics& g, int i)
    {
        auto& l = lanes[(size_t) i];
        const auto gr = l.graph;
        const auto src = proc.laneSources[i];
        const auto mode = modeOf (src);
        g.setColour (Theme::panel); g.fillRect (gr);
        g.setColour (Theme::panel.brighter (0.03f)); g.fillRect (l.label);
        g.setColour (Theme::grid.withAlpha (0.6f));
        for (auto x : barLineXs) g.drawVerticalLine (x, (float) gr.getY(), (float) gr.getBottom());
        for (float f : { 0.25f, 0.5f, 0.75f })
            g.drawHorizontalLine (gr.getBottom() - (int) (f * gr.getHeight()), (float) gr.getX(), (float) gr.getRight());

        const auto bd = proc.laneStore.breakdown (viewStart, viewStart + viewLen, gr.getWidth(), mode, level());
        const size_t P = bd.names.size();
        // map this view's participants to the ranks chosen over the range (by name)
        std::vector<int> rk (P, -1);
        for (size_t p = 0; p < P; ++p)
            for (size_t q = 0; q < l.totals.names.size() && q < l.rank.size(); ++q)
                if (l.totals.names[q] == bd.names[p]) { rk[p] = l.rank[q]; break; }
        bool any = false;
        for (int x = 0; x < (int) bd.cols.size(); ++x)
        {
            const auto& c = bd.cols[(size_t) x];
            if (! c.valid) continue;
            any = true;
            float y = (float) gr.getBottom();
            float others = 0;
            for (int r = 0; r < 7; ++r)
                for (size_t p = 0; p < P; ++p)
                    if (rk[p] == r && c.share[p] > 0)
                    {
                        const float h = c.share[p] * gr.getHeight();
                        g.setColour (paletteColour (r).withAlpha (0.85f));
                        g.fillRect ((float) (gr.getX() + x), y - h, 1.0f, h);
                        y -= h;
                    }
            for (size_t p = 0; p < P; ++p) if (rk[p] < 0) others += c.share[p];
            if (others > 0) { g.setColour (paletteColour (-1)); g.fillRect ((float) (gr.getX() + x), y - others * gr.getHeight(), 1.0f, others * gr.getHeight()); }
        }
        if (! any)
        {
            g.setColour (Theme::textDim); g.setFont (Theme::font (12.0f * fontScale()));
            juce::String msg = P == 0 ? (busLevel ? "No group tracks with a send yet (Phasing page > Include groups > Add sends)" : "No tracks with a send captured yet")
                             : bd.needsMain && ! proc.laneStore.has (refdeck::LaneStore::kMainName) ? "Needs Main captured too: play the song with RefDeck on the master"
                             : "Nothing captured in this part of the song";
            g.drawText (msg, gr, juce::Justification::centred);
        }
        // hover: the biggest three at that moment
        if (any && hoverX >= gr.getX() && hoverX < gr.getRight())
        {
            const int x = hoverX - gr.getX();
            if (x < (int) bd.cols.size() && bd.cols[(size_t) x].valid)
            {
                std::vector<std::pair<float, juce::String>> v;
                for (size_t p = 0; p < P; ++p) v.push_back ({ bd.cols[(size_t) x].share[p], juce::String::fromUTF8 (bd.names[p].c_str()) });
                std::sort (v.begin(), v.end(), [] (auto& a, auto& b) { return a.first > b.first; });
                juce::String s;
                s << "Bar " << juce::String (barOf (timeFor ((float) hoverX)), 1) << "  ";
                for (size_t k = 0; k < v.size() && k < 3 && v[k].first > 0.01f; ++k) s << "  " << v[k].second << " " << juce::roundToInt (v[k].first * 100) << "%";
                g.setFont (Theme::font (11.0f * fontScale()));
                const int tw = juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), s) + 12;
                auto box = juce::Rectangle<int> (hoverX + 8, gr.getY() + 3, tw, 16);
                if (box.getRight() > gr.getRight()) box.setX (hoverX - 8 - tw);
                g.setColour (Theme::bg.withAlpha (0.88f)); g.fillRoundedRectangle (box.toFloat(), 3.0f);
                g.setColour (Theme::text); g.drawText (s, box, juce::Justification::centred);
            }
        }
        // label: the top names with their share over the range
        auto lr = l.label.reduced (6, 0);
        lr.removeFromTop (juce::jmin (l.label.getHeight(), (int) (26 * fontScale())));
        const int lh = (int) (15 * fontScale());
        g.setFont (Theme::font (11.0f * fontScale()));
        const auto& t = l.totals;
        if (t.framesUsed > 0)
        {
            g.setColour (Theme::textDim);
            const juce::String what = mode == refdeck::LaneBreakdownMode::Peaks ? "Share of the hits (" + juce::String (t.framesUsed) + " moments)"
                                    : mode == refdeck::LaneBreakdownMode::Body ? "Share of the loudness between hits" : "Share of the loudness";
            g.drawText (what + (hasSelection() ? ", selection" : ""), lr.removeFromTop (lh), juce::Justification::centredLeft);
            float others = 0;
            for (int r = 0; r < 7; ++r)
                for (size_t q = 0; q < t.names.size() && q < l.rank.size(); ++q)
                    if (l.rank[q] == r && lr.getHeight() >= lh)
                    {
                        auto row = lr.removeFromTop (lh);
                        g.setColour (paletteColour (r)); g.fillRect (row.removeFromLeft (10).withSizeKeepingCentre (8, 8));
                        g.setColour (Theme::text);
                        g.drawText (juce::String (juce::roundToInt (t.total[q] * 100)) + "%  " + juce::String::fromUTF8 (t.names[q].c_str()), row.withTrimmedLeft (4), juce::Justification::centredLeft);
                    }
            for (size_t q = 0; q < t.names.size() && q < l.rank.size(); ++q) if (l.rank[q] < 0) others += t.total[q];
            if (others > 0.005f && lr.getHeight() >= lh)
            {
                auto row = lr.removeFromTop (lh);
                g.setColour (paletteColour (-1)); g.fillRect (row.removeFromLeft (10).withSizeKeepingCentre (8, 8));
                g.setColour (Theme::textDim); g.drawText (juce::String (juce::roundToInt (others * 100)) + "%  others", row.withTrimmedLeft (4), juce::Justification::centredLeft);
            }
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
        // how much is on screen
        const double b0 = viewStart / spb + 1.0, nBars = viewLen / spb;
        const juce::String shown = "Bars " + juce::String ((int) std::floor (b0)) + "-" + juce::String ((int) std::floor (b0 + nBars))
                                   + "  (" + juce::String (nBars, nBars < 10 ? 1 : 0) + " bars)";
        auto tag = ruler.removeFromRight (juce::jmin (ruler.getWidth() / 3, (int) (190 * fontScale()))).reduced (2, 2);
        g.setColour (Theme::panel.withAlpha (0.92f)); g.fillRoundedRectangle (tag.toFloat(), 3.0f);
        g.setColour (rulerDrag ? Theme::text : Theme::textDim); g.drawText (shown, tag, juce::Justification::centredRight);
    }

    RefDeckProcessor& proc;
    juce::TextButton levelBtn { "Level: Tracks" }, beforeBtn { "Mark before" };
    refdeck::LaneStats mainStats;
    bool busLevel = false, selecting = false;
    double selStart = -1, selEnd = -1;
    int refTick = 0;
    juce::TextButton addBtn { "+ Lane" }, removeBtn { "- Lane" }, fitBtn { "Whole song" }, followBtn { "Follow" }, recordBtn { "Record" }, clearBtn { "Clear" };
    juce::ComboBox targetBox;
    std::vector<LaneUi> lanes;
    juce::StringArray menuNames;
    std::set<juce::String> menuGroups;
    juce::String menuKey;
    std::vector<int> barLineXs;
    double viewStart = 0, viewLen = 120, dragStartView = 0, dragStartLen = 120, dragAnchor = 0;
    bool rulerDrag = false;
    int dragStartY = 0;
    int dragStartX = 0, hoverX = -1, statsTick = 0;
    bool everFitted = false;
    float scale = 1.0f;
};
