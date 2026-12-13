#pragma once
#include "Theme.h"
#include "../PluginProcessor.h"

// Turn the loop on; with no loop drawn yet, start a 4-bar loop (at Ableton's tempo) at the playhead
inline void loopOnOrCreate (RefDeckProcessor& proc, RefTrack& t, bool on)
{
    if (on && ! t.hasLoopRegion())
    {
        const double rate = proc.getSampleRateSafe() > 0 ? proc.getSampleRateSafe() : 48000.0;
        const double bpm = proc.getHostBpm() > 1 ? proc.getHostBpm() : 120.0;
        const double barSec = 60.0 / bpm * 4.0 / std::max (1, proc.getTimeSigDen()) * std::max (1, proc.getTimeSigNum());
        const double start = juce::jlimit (0.0, t.lengthSec.load(), (double) t.playPos.load() / rate);
        t.setLoop (start, start + 4.0 * barSec);
    }
    t.loopOn.store (on);
}

// Loop tools: halve, double, step back / forward by the loop's own length
class LoopTools : public juce::Component
{
public:
    explicit LoopTools (RefDeckProcessor& p) : proc (p)
    {
        const char* labels[] = { "1/2", "x2", "<<", ">>" };
        const char* tips[] = { "Halve the loop", "Double the loop", "Move the loop back by its length", "Move the loop forward by its length" };
        for (int i = 0; i < 4; ++i)
        {
            auto* b = btns.add (new juce::TextButton (labels[i]));
            b->setTooltip (tips[i]);
            b->onClick = [this, i]
            {
                auto t = proc.getTrack (proc.getSelectedIndex());
                if (t == nullptr) return;
                if (! t->hasLoopRegion()) loopOnOrCreate (proc, *t, true);
                if (i == 0) t->loopHalve();
                if (i == 1) t->loopDouble();
                if (i == 2) t->loopStep (-1);
                if (i == 3) t->loopStep (1);
                if (t->loopOn.load()) proc.requestSeek (t->loopStartSec.load());
                if (onChange) onChange();
            };
            addAndMakeVisible (b);
        }
    }
    void resized() override
    {
        auto r = getLocalBounds();
        auto top = r.removeFromTop (r.getHeight() / 2);
        btns[0]->setBounds (top.removeFromLeft (top.getWidth() / 2).reduced (1));
        btns[1]->setBounds (top.reduced (1));
        btns[2]->setBounds (r.removeFromLeft (r.getWidth() / 2).reduced (1));
        btns[3]->setBounds (r.reduced (1));
    }
    std::function<void()> onChange;
private:
    RefDeckProcessor& proc;
    juce::OwnedArray<juce::TextButton> btns;
};

// Four cue buttons for the selected reference.
//   click an empty cue: set it at the playhead.  click a set cue: make it active and jump there.
//   right-click: set to playhead / delete.
class CueButtons : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit CueButtons (RefDeckProcessor& p) : proc (p)
    {
        setTooltip ("Cues 1-4: click an empty cue to set it at the playhead, click a set cue to jump there. Right-click for more. Drag markers on the waveform to move them.");
    }

    void paint (juce::Graphics& g) override
    {
        auto t = proc.getTrack (proc.getSelectedIndex());
        const float w = getWidth() / (float) RefTrack::kCues;
        for (int i = 0; i < RefTrack::kCues; ++i)
        {
            auto r = juce::Rectangle<float> (w * i, 0, w, (float) getHeight()).reduced (1.5f, 1.0f);
            const bool set = t && t->cues[i].load() >= 0.0;
            const bool active = t && t->activeCue.load() == i;
            g.setColour (active ? Theme::cue.withAlpha (0.75f) : set ? Theme::panelHi.brighter (0.15f) : Theme::panelHi.darker (0.2f));
            g.fillRoundedRectangle (r, 3);
            g.setColour (active ? Theme::bg : set ? Theme::text : Theme::textDim);
            g.setFont (Theme::font (12.0f, true));
            g.drawText (juce::String (i + 1), r, juce::Justification::centred);
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        auto t = proc.getTrack (proc.getSelectedIndex());
        if (t == nullptr || t->state.load() != RefTrack::Ready) return;
        const int i = juce::jlimit (0, RefTrack::kCues - 1, (int) (e.x / (getWidth() / (float) RefTrack::kCues)));
        const double rate = proc.getSampleRateSafe() > 0 ? proc.getSampleRateSafe() : 48000.0;
        const double here = juce::jlimit (0.0, t->lengthSec.load(), (double) t->playPos.load() / rate);
        if (e.mods.isPopupMenu())
        {
            juce::PopupMenu m;
            m.addItem (1, "Set cue " + juce::String (i + 1) + " to the playhead (" + Theme::formatTime (here) + ")");
            m.addItem (2, "Delete cue " + juce::String (i + 1), i > 0 && t->cues[i].load() >= 0.0);
            m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this), [this, t, i, here] (int r)
            {
                if (r == 1) { t->setCue (i, here); t->selectCue (i); }
                if (r == 2) t->deleteCue (i);
                if (onChange) onChange();
                repaint();
            });
            return;
        }
        if (t->cues[i].load() < 0.0) t->setCue (i, here);
        t->selectCue (i);
        proc.requestSeek (t->cueSec.load());
        if (onChange) onChange();
        repaint();
    }

    std::function<void()> onChange;

private:
    RefDeckProcessor& proc;
};

// Zoomable overview of the selected reference with playhead, cue marker and loop region.
//   click         set the cue point (and jump there, except in Sync mode)
//   alt-click     jump without moving the cue
//   shift-drag    draw a loop region (turns loop on)
//   wheel         zoom around the mouse; horizontal scroll pans; double-click resets zoom
class WaveformView : public juce::Component
{
public:
    explicit WaveformView (RefDeckProcessor& p) : proc (p) {}

    std::function<void()> onChange;
    bool stereo = false;  // draw left and right as separate lanes (Playback page)

    void tick() { repaint(); }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (Theme::bg); g.fillRoundedRectangle (r, 5);
        auto t = proc.getTrack (proc.getSelectedIndex());
        if (t == nullptr || t->state.load() != RefTrack::Ready || t->thumbMin.empty())
        {
            g.setColour (Theme::textDim); g.setFont (Theme::font (12.0f));
            g.drawText (t == nullptr ? "No reference selected" : "Loading...", r, juce::Justification::centred);
            return;
        }
        const double len = t->lengthSec.load();
        clampView (len);
        auto inner = r.reduced (2, 4);
        // zoomed in: a whole-song overview strip on top; the bright box is the part shown below
        if (viewLen < len - 0.01)
        {
            auto ov = inner.removeFromTop (12.0f);
            inner.removeFromTop (3.0f);
            overviewArea = ov;
            const int n = (int) t->thumbMin.size();
            g.setColour (Theme::streamB.withAlpha (0.35f));
            for (int px = 0; px < (int) ov.getWidth(); ++px)
            {
                const int i0 = juce::jlimit (0, n - 1, (int) ((double) px / ov.getWidth() * n));
                const int i1 = juce::jlimit (i0 + 1, n, (int) ((double) (px + 1) / ov.getWidth() * n));
                float hi = 0;
                for (int i = i0; i < i1; ++i) hi = std::max (hi, std::max (t->thumbMax[(size_t) i], -t->thumbMin[(size_t) i]));
                g.drawVerticalLine ((int) (ov.getX() + px), ov.getCentreY() - hi * ov.getHeight() * 0.5f, ov.getCentreY() + hi * ov.getHeight() * 0.5f);
            }
            auto vis = juce::Rectangle<float> (ov.getX() + (float) (viewStart / len) * ov.getWidth(), ov.getY(),
                                               std::max (4.0f, (float) (viewLen / len) * ov.getWidth()), ov.getHeight());
            g.setColour (Theme::text.withAlpha (0.18f)); g.fillRect (vis);
            g.setColour (Theme::text.withAlpha (0.6f)); g.drawRect (vis, 1.0f);
            const double rate0 = proc.getSampleRateSafe() > 0 ? proc.getSampleRateSafe() : 48000.0;
            g.setColour (juce::Colours::white.withAlpha (0.8f));
            g.drawVerticalLine ((int) (ov.getX() + (float) ((double) t->playPos.load() / rate0 / len) * ov.getWidth()), ov.getY(), ov.getBottom());
        }
        else overviewArea = {};

        // loop region
        if (t->loopOn.load() || shiftDragging)
        {
            const float x0 = xForTime (t->loopStartSec.load(), inner), x1 = xForTime (t->loopEndSec.load(), inner);
            g.setColour (Theme::loop.withAlpha (t->loopOn.load() ? 0.16f : 0.08f));
            g.fillRect (juce::Rectangle<float>::leftTopRightBottom (std::max (x0, inner.getX()), inner.getY(), std::min (x1, inner.getRight()), inner.getBottom()));
            g.setColour (Theme::loop.withAlpha (0.8f));
            g.drawVerticalLine ((int) x0, inner.getY(), inner.getBottom());
            g.drawVerticalLine ((int) x1, inner.getY(), inner.getBottom());
            // the loop bar: drag it to move the loop, drag an edge to resize
            g.setColour (Theme::loop.withAlpha (t->loopOn.load() ? 0.85f : 0.4f));
            g.fillRect (juce::Rectangle<float>::leftTopRightBottom (std::max (x0, inner.getX()), inner.getBottom() - 7.0f, std::min (x1, inner.getRight()), inner.getBottom()));
        }

        // waveform
        auto drawLane = [&] (juce::Rectangle<float> lane, const std::vector<float>& tmin, const std::vector<float>& tmax)
        {
            const int n = (int) tmin.size();
            if (n == 0) return;
            const float midY = lane.getCentreY(), halfH = lane.getHeight() * 0.5f;
            g.setColour (Theme::streamB.withAlpha (0.75f));
            for (int px = 0; px < (int) lane.getWidth(); ++px)
            {
                const double t0 = viewStart + viewLen * px / lane.getWidth(), t1 = viewStart + viewLen * (px + 1) / lane.getWidth();
                int i0 = (int) (t0 / len * n), i1 = std::max (i0 + 1, (int) (t1 / len * n));
                i0 = juce::jlimit (0, n - 1, i0); i1 = juce::jlimit (1, n, i1);
                float lo = 0, hi = 0;
                for (int i = i0; i < i1; ++i) { lo = std::min (lo, tmin[(size_t) i]); hi = std::max (hi, tmax[(size_t) i]); }
                g.drawVerticalLine ((int) (lane.getX() + px), midY - hi * halfH, midY - lo * halfH + 1);
            }
            g.setColour (Theme::grid);
            g.drawHorizontalLine ((int) midY, lane.getX(), lane.getRight());
        };
        if (stereo && ! t->thumbLMin.empty())
        {
            auto lanes = inner.reduced (0, 4);
            auto top = lanes.removeFromTop (lanes.getHeight() * 0.5f - 3);
            lanes.removeFromTop (6);
            drawLane (top, t->thumbLMin, t->thumbLMax);
            drawLane (lanes, t->thumbRMin, t->thumbRMax);
            g.setColour (Theme::bg.withAlpha (0.8f));
            g.setFont (Theme::font (12.0f, true));
            for (auto [lane, name] : { std::pair<juce::Rectangle<float>, const char*> { top, "L" }, { lanes, "R" } })
            {
                auto tag = juce::Rectangle<float> (lane.getRight() - 22, lane.getY() + 4, 18, 16);   // right edge: cue flags sit top-left
                g.setColour (Theme::bg.withAlpha (0.85f)); g.fillRoundedRectangle (tag, 3);
                g.setColour (Theme::text); g.drawText (name, tag, juce::Justification::centred);
            }
        }
        else
            drawLane (inner, t->thumbMin, t->thumbMax);

        // cues 1-4 (the active one bright)
        for (int c = 0; c < RefTrack::kCues; ++c)
        {
            const double ct = t->cues[c].load();
            if (ct < 0.0) continue;
            const float cx = xForTime (ct, inner);
            if (cx < inner.getX() - 6 || cx > inner.getRight() + 6) continue;
            const bool active = t->activeCue.load() == c;
            g.setColour (active ? Theme::cue : Theme::cue.withAlpha (0.45f));
            g.drawVerticalLine ((int) cx, inner.getY(), inner.getBottom());
            auto flag = juce::Rectangle<float> (cx, inner.getY(), 13, 13);
            g.fillRect (flag);
            g.setColour (Theme::bg); g.setFont (Theme::font (10.0f, true));
            g.drawText (juce::String (c + 1), flag, juce::Justification::centred);
        }

        // playhead
        const double rate = proc.getSampleRateSafe() > 0 ? proc.getSampleRateSafe() : 48000.0;
        const double ph = (double) t->playPos.load() / rate;
        if (ph >= 0 && ph <= len)
        {
            g.setColour (juce::Colours::white.withAlpha (proc.refRunning.load() ? 0.95f : 0.45f));
            g.fillRect (xForTime (ph, inner) - 0.75f, inner.getY(), 1.5f, inner.getHeight());
        }

        g.setColour (Theme::textDim); g.setFont (Theme::font (11.0f));
        g.drawText (Theme::formatTime (std::max (0.0, ph)) + " / " + Theme::formatTime (len) + "   cue " + juce::String (t->activeCue.load() + 1) + " at " + Theme::formatTime (t->cueSec.load())
                        + (viewLen < len - 0.01 ? "   zoom x" + juce::String (len / viewLen, 1) : juce::String()),
                    r.reduced (8, 3), juce::Justification::bottomRight);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        auto t = proc.getTrack (proc.getSelectedIndex());
        if (t == nullptr || t->state.load() != RefTrack::Ready) return;
        if (! overviewArea.isEmpty() && overviewArea.expanded (0, 2).contains (e.position)) { draggingOverview = true; panOverview (e.position.x, *t); return; }
        const double tm = timeForX (e.position.x);
        const int near = cueNear (*t, e.position.x);
        if (e.mods.isPopupMenu())
        {
            if (near > 0) { t->deleteCue (near); if (onChange) onChange(); return; }
            showLoopMenu (t, tm);
            return;
        }
        // loop edges and the loop bar (bottom strip of the loop region)
        if (t->loopOn.load() || t->hasLoopRegion())
        {
            auto inner = getLocalBounds().toFloat().reduced (2, 4);
            const float x0 = xForTime (t->loopStartSec.load(), inner), x1 = xForTime (t->loopEndSec.load(), inner);
            if (t->hasLoopRegion() && std::abs (e.position.x - x0) < 5.0f) { loopDrag = 1; return; }
            if (t->hasLoopRegion() && std::abs (e.position.x - x1) < 5.0f) { loopDrag = 2; return; }
            if (e.position.y > inner.getBottom() - 10.0f && e.position.x > x0 && e.position.x < x1)
            {
                loopDrag = 3; loopGrabOffset = tm - t->loopStartSec.load(); return;
            }
        }
        if (e.mods.isShiftDown()) { shiftDragging = true; dragAnchor = tm; t->loopStartSec.store (tm); t->loopEndSec.store (tm); return; }
        if (e.mods.isAltDown()) { proc.requestSeek (tm); return; }
        if (near >= 0) { t->selectCue (near); draggingCue = near; proc.requestSeek (t->cueSec.load()); if (onChange) onChange(); return; }
        t->setCue (t->activeCue.load(), tm);
        draggingCue = t->activeCue.load();
        proc.requestSeek (tm);
        if (onChange) onChange();
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (draggingOverview) { if (auto t = proc.getTrack (proc.getSelectedIndex())) panOverview (e.position.x, *t); return; }
        if (loopDrag > 0)
        {
            if (auto t = proc.getTrack (proc.getSelectedIndex()))
            {
                const double tm = timeForX (e.position.x), s0 = t->loopStartSec.load(), e0 = t->loopEndSec.load();
                if (loopDrag == 1) t->setLoop (std::min (tm, e0 - 0.25), e0);
                if (loopDrag == 2) t->setLoop (s0, std::max (tm, s0 + 0.25));
                if (loopDrag == 3)
                {
                    const double l = e0 - s0, ns = juce::jlimit (0.0, std::max (0.0, t->lengthSec.load() - l), tm - loopGrabOffset);
                    t->setLoop (ns, ns + l);
                }
                repaint();
            }
            return;
        }
        if (draggingCue >= 0 && e.getDistanceFromDragStart() > 2)
        {
            if (auto t = proc.getTrack (proc.getSelectedIndex())) { t->setCue (draggingCue, timeForX (e.position.x)); repaint(); }
            return;
        }
        if (! shiftDragging) return;
        auto t = proc.getTrack (proc.getSelectedIndex());
        if (t == nullptr) return;
        const double tm = timeForX (e.position.x);
        t->loopStartSec.store (std::min (dragAnchor, tm));
        t->loopEndSec.store (std::max (dragAnchor, tm));
        repaint();
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (draggingOverview) { draggingOverview = false; return; }
        if (loopDrag > 0) { loopDrag = 0; if (onChange) onChange(); return; }
        if (draggingCue >= 0)
        {
            if (e.getDistanceFromDragStart() > 2)
                if (auto t = proc.getTrack (proc.getSelectedIndex())) { t->selectCue (draggingCue); proc.requestSeek (t->cueSec.load()); }
            draggingCue = -1;
            if (onChange) onChange();
            return;
        }
        if (! shiftDragging) return;
        shiftDragging = false;
        if (auto t = proc.getTrack (proc.getSelectedIndex()))
            t->loopOn.store (t->loopEndSec.load() - t->loopStartSec.load() > 0.25);
        if (onChange) onChange();
    }

    void mouseDoubleClick (const juce::MouseEvent&) override { viewStart = 0; viewLen = 1e9; repaint(); }

    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
    {
        auto t = proc.getTrack (proc.getSelectedIndex());
        if (t == nullptr) return;
        const double len = t->lengthSec.load();
        clampView (len);
        if (std::abs (w.deltaX) > std::abs (w.deltaY))
            viewStart -= w.deltaX * viewLen * 0.5;
        else
        {
            const double anchor = timeForX (e.position.x);
            const double factor = std::pow (0.8, w.deltaY * 4.0);
            const double newLen = juce::jlimit (std::min (2.0, len), len, viewLen * factor);
            viewStart = anchor - (anchor - viewStart) * newLen / viewLen;
            viewLen = newLen;
        }
        clampView (len);
        repaint();
    }

private:
    void clampView (double len)
    {
        if (len <= 0) return;
        viewLen = juce::jlimit (std::min (2.0, len), len, viewLen);
        viewStart = juce::jlimit (0.0, len - viewLen, viewStart);
    }
    float xForTime (double t, juce::Rectangle<float> r) const { return r.getX() + (float) ((t - viewStart) / viewLen) * r.getWidth(); }
    double timeForX (float x) const
    {
        auto r = getLocalBounds().toFloat().reduced (2, 4);
        return juce::jmax (0.0, viewStart + viewLen * juce::jlimit (0.0, 1.0, (double) ((x - r.getX()) / r.getWidth())));
    }

    // a cue marker under the mouse: its line (+-5 px) or its numbered flag to the right of the line
    int cueNear (const RefTrack& t, float x) const
    {
        auto inner = getLocalBounds().toFloat().reduced (2, 4);
        int best = -1; float bestD = 1e9f;
        for (int c = 0; c < RefTrack::kCues; ++c)
        {
            const double ct = t.cues[c].load();
            if (ct < 0.0) continue;
            const float lx = xForTime (ct, inner);
            if (x < lx - 5.0f || x > lx + 14.0f) continue;
            const float d = std::abs (x - lx);
            if (d < bestD) { bestD = d; best = c; }
        }
        return best;
    }

    RefDeckProcessor& proc;
    int draggingCue = -1;
    double viewStart = 0, viewLen = 1e9;
    bool shiftDragging = false, draggingOverview = false;
    int loopDrag = 0;              // 1 = start edge, 2 = end edge, 3 = whole loop
    double loopGrabOffset = 0.0;

    void showLoopMenu (RefTrackPtr t, double tm)
    {
        juce::PopupMenu m;
        const bool has = t->hasLoopRegion();
        m.addItem (1, "Start a 4-bar loop here");
        m.addItem (2, t->loopOn.load() ? "Loop off" : "Loop on", has);
        m.addSeparator();
        m.addItem (3, "Halve the loop", has);
        m.addItem (4, "Double the loop", has);
        m.addItem (5, "Move the loop back by its length", has);
        m.addItem (6, "Move the loop forward by its length", has);
        m.addItem (7, "Move the loop start to the end (next section)", has);
        m.addSeparator();
        m.addItem (8, "Reset the loop (full length, off)", has);
        m.showMenuAsync (juce::PopupMenu::Options(), [this, t, tm] (int r)
        {
            if (r == 1) { t->loopOn.store (false); t->setLoop (tm, tm); proc.requestSeek (tm);
                          const double rate = proc.getSampleRateSafe() > 0 ? proc.getSampleRateSafe() : 48000.0;
                          t->playPos.store ((juce::int64) (tm * rate)); loopOnOrCreate (proc, *t, true); }
            if (r == 2) t->loopOn.store (! t->loopOn.load());
            if (r == 3) t->loopHalve();
            if (r == 4) t->loopDouble();
            if (r == 5) t->loopStep (-1);
            if (r == 6 || r == 7) t->loopStep (1);
            if (r == 8) t->loopReset();
            if (onChange) onChange();
            repaint();
        });
    }
    juce::Rectangle<float> overviewArea;

    void panOverview (float x, const RefTrack& t)
    {
        const double len = t.lengthSec.load();
        const double centre = (double) ((x - overviewArea.getX()) / overviewArea.getWidth()) * len;
        viewStart = centre - viewLen * 0.5;
        clampView (len);
        repaint();
    }
    double dragAnchor = 0;
};
