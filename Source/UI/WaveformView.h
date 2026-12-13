#pragma once
#include "Theme.h"
#include "../PluginProcessor.h"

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
        const auto inner = r.reduced (2, 4);

        // loop region
        if (t->loopOn.load() || shiftDragging)
        {
            const float x0 = xForTime (t->loopStartSec.load(), inner), x1 = xForTime (t->loopEndSec.load(), inner);
            g.setColour (Theme::loop.withAlpha (t->loopOn.load() ? 0.16f : 0.08f));
            g.fillRect (juce::Rectangle<float>::leftTopRightBottom (std::max (x0, inner.getX()), inner.getY(), std::min (x1, inner.getRight()), inner.getBottom()));
            g.setColour (Theme::loop.withAlpha (0.8f));
            g.drawVerticalLine ((int) x0, inner.getY(), inner.getBottom());
            g.drawVerticalLine ((int) x1, inner.getY(), inner.getBottom());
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
                auto tag = juce::Rectangle<float> (lane.getX() + 4, lane.getY() + 4, 18, 16);
                g.setColour (Theme::bg.withAlpha (0.85f)); g.fillRoundedRectangle (tag, 3);
                g.setColour (Theme::text); g.drawText (name, tag, juce::Justification::centred);
            }
        }
        else
            drawLane (inner, t->thumbMin, t->thumbMax);

        // cue
        const float cx = xForTime (t->cueSec.load(), inner);
        g.setColour (Theme::cue);
        g.drawVerticalLine ((int) cx, inner.getY(), inner.getBottom());
        juce::Path tri; tri.addTriangle (cx - 5, inner.getY(), cx + 5, inner.getY(), cx, inner.getY() + 7);
        g.fillPath (tri);

        // playhead
        const double rate = proc.getSampleRateSafe() > 0 ? proc.getSampleRateSafe() : 48000.0;
        const double ph = (double) t->playPos.load() / rate;
        if (ph >= 0 && ph <= len)
        {
            g.setColour (juce::Colours::white.withAlpha (proc.refRunning.load() ? 0.95f : 0.45f));
            g.fillRect (xForTime (ph, inner) - 0.75f, inner.getY(), 1.5f, inner.getHeight());
        }

        g.setColour (Theme::textDim); g.setFont (Theme::font (11.0f));
        g.drawText (Theme::formatTime (std::max (0.0, ph)) + " / " + Theme::formatTime (len) + "   cue " + Theme::formatTime (t->cueSec.load())
                        + (viewLen < len - 0.01 ? "   zoom x" + juce::String (len / viewLen, 1) : juce::String()),
                    r.reduced (8, 3), juce::Justification::bottomRight);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        auto t = proc.getTrack (proc.getSelectedIndex());
        if (t == nullptr || t->state.load() != RefTrack::Ready) return;
        const double tm = timeForX (e.position.x);
        if (e.mods.isShiftDown()) { shiftDragging = true; dragAnchor = tm; t->loopStartSec.store (tm); t->loopEndSec.store (tm); return; }
        if (e.mods.isAltDown()) { proc.requestSeek (tm); return; }
        t->cueSec.store (tm);
        proc.requestSeek (tm);
        if (onChange) onChange();
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (! shiftDragging) return;
        auto t = proc.getTrack (proc.getSelectedIndex());
        if (t == nullptr) return;
        const double tm = timeForX (e.position.x);
        t->loopStartSec.store (std::min (dragAnchor, tm));
        t->loopEndSec.store (std::max (dragAnchor, tm));
        repaint();
    }

    void mouseUp (const juce::MouseEvent&) override
    {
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

    RefDeckProcessor& proc;
    double viewStart = 0, viewLen = 1e9;
    bool shiftDragging = false;
    double dragAnchor = 0;
};
