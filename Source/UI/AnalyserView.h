#pragma once
#include "Theme.h"
#include "../Analyser.h"
#include "../PluginProcessor.h"

enum class Page { Spectrum = 0, Stereo, Correlation, Dynamics, Loudness, Playback, StereoImage, Report, Phasing, Lanes };
enum class Layout { Single = 0, Dual, Layered };

// What the listening filter currently passes, from the parameters
inline refdeck::FilterRange currentFilterRange (juce::AudioProcessorValueTreeState& s)
{
    return refdeck::passRange ((refdeck::FilterType) juce::jlimit (0, 2, (int) s.getRawParameterValue (ParamIDs::filterType)->load()),
                               s.getRawParameterValue (ParamIDs::filterFreq)->load(),
                               s.getRawParameterValue (ParamIDs::filterWidth)->load());
}

inline juce::String filterRangeText (juce::AudioProcessorValueTreeState& s)
{
    const auto t = (int) s.getRawParameterValue (ParamIDs::filterType)->load();
    const auto e = currentFilterRange (s);
    if (t == 1) return "below " + Theme::formatHz (e.highHz);
    if (t == 2) return "above " + Theme::formatHz (e.lowHz);
    return Theme::formatHz (juce::jmax (20.0, e.lowHz)) + " - " + Theme::formatHz (juce::jmin (20000.0, e.highHz));
}

inline void setParamPlain (juce::AudioProcessorValueTreeState& s, const char* id, float plain)
{
    if (auto* p = s.getParameter (id))
    {
        p->beginChangeGesture();
        p->setValueNotifyingHost (p->convertTo0to1 (plain));
        p->endChangeGesture();
    }
}

class AnalyserView : public juce::Component
{
public:
    AnalyserView (RefDeckProcessor& p, Analyser& a) : proc (p), analyser (a) { setOpaque (true); }

    Page page = Page::Spectrum;
    Layout layout = Layout::Layered;
    bool showA = true, showB = true;
    float rangeDb = 60.0f;   // spectrum span
    float topDb = 0.0f;      // spectrum top
    bool filterLatch = false; // keep the listen filter on after releasing the mouse
    // Stereo Image page
    float imageRange = 1.0f;            // horizontal zoom: 1 = full left/right, 0.25 = +-25 %
    double zoomLoHz = 20.0, zoomHiHz = 20000.0;
    // Correlation page
    bool corrShowRange = true;   // min/max envelope
    bool corrHistory = false;    // full-band correlation over time instead of across frequency
    double historySeconds = 0.0; // 0 = fit everything recorded (up to 10 min)
    // Spectrum page: which lines to draw
    bool showPeak = true, showHold = false, showAvg = true;
    bool zoomLink = false;       // frequency zoom follows the listening filter
    // Spectrum page Sources overlay: the frequency range being examined (Cmd-drag on the graph to pick one)
    bool sourcesOn = false;
    double srcLoHz = 20.0, srcHiHz = 60.0;
    std::function<void (double, double)> onSourcesRange;
    // Dynamics page
    bool dynBands = false;       // false = PSR view, true = peak-to-average per band
    bool postFilter = false;     // PSR of just the filtered band
    float psrTarget = 8.0f;
    bool autoScale = false;
    // Loudness page history
    bool histI = false, histS = true, histM = false;
    double loudHistSeconds = 60.0;  // 0 = fit
    bool frozen = false;            // badge when the graphs are paused / latched
    juce::uint32 lastBlocks = 0;
    int staleTicks = 0;

    // called by the editor at ~30 Hz (not while frozen or latched)
    void tick()
    {
        const float gain[2] = { proc.getMatchGainA(), currentTrackMatch() };
        // audio has to keep arriving: if the host stops calling us (sleep, audio dropout)
        // while still reporting "playing", stop counting rather than repeating stale values
        const auto blocks = proc.blocksProcessed.load (std::memory_order_relaxed);
        if (blocks != lastBlocks) { lastBlocks = blocks; staleTicks = 0; } else ++staleTicks;
        const bool fresh = staleTicks < 15;   // ~0.5 s at 30 Hz
        const bool running[2] = { fresh && proc.isHostPlaying(), fresh && proc.refRunning.load() };
        const refdeck::LoudnessMeter* m[2] = { &proc.meterA, &proc.meterB };
        const refdeck::LoudnessMeter* mf[2] = { &proc.meterAF, &proc.meterBF };
        for (int s = 0; s < 2; ++s)
        {
            if (! running[s]) { loudI[s].push (kGap); loudS[s].push (kGap); loudM[s].push (kGap); psr[s].push (kGap); continue; }
            auto add = [&] (float v) { return v > -70.0f ? v + gain[s] : kGap; };
            const float I = m[s]->getIntegrated();
            loudI[s].push (add (I));
            loudS[s].push (add (m[s]->shortTerm.load()));
            loudM[s].push (add (m[s]->momentary.load()));
            const auto* pm = postFilter ? mf[s] : m[s];
            const float st = pm->shortTerm.load();
            if (st > -70.0f)
            {
                const float v = std::max (0.0f, pm->shortTermPeak.load() - st);
                psr[s].push (v);
                ++psrTotal[s];
                if (v >= psrTarget) ++psrAbove[s];
            }
            else psr[s].push (kGap);
        }
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (Theme::panel);
        if (! showA && ! showB)
        {
            g.setColour (Theme::textDim); g.setFont (Theme::font (15.0f));
            g.drawText ("Both streams are hidden. Turn on A or B (top right of this page) to show the graphs.",
                        getLocalBounds().reduced (20), juce::Justification::centred);
            return;
        }
        if (page == Page::Loudness) { paintLoudness (g); paintFrozen (g); return; }
        if (page == Page::StereoImage) { paintImage (g); return; }
        if (page == Page::Correlation && corrHistory) { paintCorrHistory (g); return; }
        if (page == Page::Dynamics && ! dynBands) { paintDynamics (g); paintFrozen (g); return; }

        auto areas = graphAreas();
        for (size_t i = 0; i < areas.size(); ++i)
        {
            auto r = areas[i].area;
            paintGrid (g, r);
            const auto& bands = analyser.getBands();
            if (bands.empty()) continue;
            for (int s : areas[i].streams)
                paintStream (g, r, s);
            if (areas.size() > 1)
            {
                g.setColour (areas[i].streams.size() == 1 ? colourFor (areas[i].streams[0]) : Theme::text);
                g.setFont (Theme::font (13.0f, true));
                g.drawText (areas[i].streams.size() == 1 ? (areas[i].streams[0] == 0 ? "A  Mix" : "B  Reference") : "",
                            r.reduced (8, 4).removeFromTop (18), juce::Justification::topLeft);
            }
            paintFilter (g, r);
            if (page == Page::Spectrum && sourcesOn) paintSourcesRange (g, r);
            if (page == Page::Correlation) paintCorrMeters (g, r, areas[i].streams);
        }
        paintCrosshair (g, areas);
        paintFrozen (g);

        if (! anyActive())
        {
            g.setColour (Theme::textDim);
            g.setFont (Theme::font (14.0f));
            g.drawText ("Press play in Ableton (or Play in Manual mode) to analyse", getLocalBounds(), juce::Justification::centred);
        }
    }

    void resized() override {}

    void mouseMove (const juce::MouseEvent& e) override
    {
        hover = e.position;
        const bool edge = graphHasFrequencies() && filterEdgeAt (e.position) != 0;
        setMouseCursor (edge ? (page == Page::StereoImage ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::LeftRightResizeCursor)
                             : juce::MouseCursor::NormalCursor);
        repaint();
    }
    void mouseExit (const juce::MouseEvent&) override { hover = { -1, -1 }; repaint(); }

    bool graphHasFrequencies() const
    {
        return ! (page == Page::Loudness || page == Page::Playback || (page == Page::Correlation && corrHistory) || (page == Page::Dynamics && ! dynBands));
    }

    // Click: listen to the band under the mouse (a new filter starts as a 2-octave band).
    // Right-click: filter on/off.  Alt-click: reset the filter (off, back to a 2-octave band).
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (! graphHasFrequencies()) return;
        auto r = areaAt (e.position);
        if (r.isEmpty()) return;
        auto* on = proc.apvts.getRawParameterValue (ParamIDs::filterOn);
        if (e.mods.isPopupMenu())
        {
            setParamPlain (proc.apvts, ParamIDs::filterOn, on->load() > 0.5f ? 0.0f : 1.0f);
            return;
        }
        if (e.mods.isAltDown())
        {
            setParamPlain (proc.apvts, ParamIDs::filterOn, 0.0f);
            setParamPlain (proc.apvts, ParamIDs::filterType, 0.0f);
            setParamPlain (proc.apvts, ParamIDs::filterWidth, 2.0f);
            return;
        }
        if (! e.mods.isLeftButtonDown()) return;
        // Sources overlay: Cmd-drag picks the frequency range to examine
        if (page == Page::Spectrum && sourcesOn && e.mods.isCommandDown())
        {
            srcDrag = true; srcAnchorHz = juce::jlimit (20.0, 20000.0, freqAt (e.position, r));
            return;
        }
        // grab an edge of the band and drag it
        if ((edgeDrag = filterEdgeAt (e.position)) != 0) { dragging = true; return; }
        // Shift-click below / inside / above the band: hear below it, the band, or above it
        if (e.mods.isShiftDown() && on->load() > 0.5f)
        {
            const auto fr = currentFilterRange (proc.apvts);
            const double f = freqAt (e.position, r);
            if (f < fr.lowHz)       { setParamPlain (proc.apvts, ParamIDs::filterFreq, (float) fr.lowHz);  setParamPlain (proc.apvts, ParamIDs::filterType, 1.0f); }
            else if (f > fr.highHz) { setParamPlain (proc.apvts, ParamIDs::filterFreq, (float) fr.highHz); setParamPlain (proc.apvts, ParamIDs::filterType, 2.0f); }
            return;
        }
        dragging = true;
        if (on->load() < 0.5f && (int) proc.apvts.getRawParameterValue (ParamIDs::filterType)->load() == 0)
            setParamPlain (proc.apvts, ParamIDs::filterWidth, 2.0f);
        setParamPlain (proc.apvts, ParamIDs::filterFreq, (float) freqAt (e.position, r));
        setParamPlain (proc.apvts, ParamIDs::filterOn, 1.0f);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        hover = e.position;
        if (srcDrag)
        {
            auto ar = areaAt ({ juce::jlimit (0.0f, (float) getWidth() - 1, e.position.x), (float) getHeight() * 0.5f });
            if (ar.isEmpty()) ar = graphAreas().front().area;
            const double f = juce::jlimit (20.0, 20000.0, freqAt (e.position, ar));
            double lo = juce::jmin (f, srcAnchorHz), hi = juce::jmax (f, srcAnchorHz);
            if (hi < lo * 1.12) hi = juce::jmin (20000.0, lo * 1.12);   // at least ~1/6 octave
            srcLoHz = lo; srcHiHz = hi;
            if (onSourcesRange) onSourcesRange (lo, hi);
            repaint();
            return;
        }
        if (! dragging) return;
        auto r = areaAt ({ juce::jlimit (0.0f, (float) getWidth() - 1, e.position.x), (float) getHeight() * 0.5f });
        if (r.isEmpty()) r = graphAreas().front().area;
        if (edgeDrag != 0)
        {
            const double f = juce::jlimit (20.0, 20000.0, freqAt (e.position, r));
            const int type = (int) proc.apvts.getRawParameterValue (ParamIDs::filterType)->load();
            if (type != 0) { setParamPlain (proc.apvts, ParamIDs::filterFreq, (float) f); return; }   // low/high-pass: the edge is the cutoff
            const auto fr = currentFilterRange (proc.apvts);
            double lo = edgeDrag == 1 ? f : fr.lowHz, hi = edgeDrag == 2 ? f : fr.highHz;
            if (hi < lo * 2.0) { if (edgeDrag == 1) lo = hi / 2.0; else hi = lo * 2.0; }   // at least an octave
            setParamPlain (proc.apvts, ParamIDs::filterWidth, (float) juce::jlimit (1.0, 10.0, std::log2 (hi / lo)));
            setParamPlain (proc.apvts, ParamIDs::filterFreq, (float) juce::jlimit (20.0, 20000.0, std::sqrt (lo * hi)));
            return;
        }
        setParamPlain (proc.apvts, ParamIDs::filterFreq, (float) freqAt (e.position, r));
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        if (srcDrag) { srcDrag = false; return; }
        if (dragging && ! filterLatch && edgeDrag == 0) setParamPlain (proc.apvts, ParamIDs::filterOn, 0.0f);
        dragging = false;
        edgeDrag = 0;
    }

    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& w) override
    {
        if (! graphHasFrequencies()) return;
        const float cur = proc.apvts.getRawParameterValue (ParamIDs::filterWidth)->load();
        const float delta = (std::abs (w.deltaY) > 0.0f ? w.deltaY : w.deltaX) * (w.isReversed ? -1.0f : 1.0f);
        setParamPlain (proc.apvts, ParamIDs::filterWidth, juce::jlimit (1.0f, 10.0f, cur + delta * 2.0f));
    }

    void resetHistory()
    {
        for (int s = 0; s < 2; ++s) { loudI[s] = {}; loudS[s] = {}; loudM[s] = {}; psr[s] = {}; psrAbove[s] = psrTotal[s] = 0; }
    }

private:
    static constexpr float kGap = -999.0f;
    static constexpr int kHistLen = 30 * 600;   // 10 minutes at 30 Hz
    struct TimeHist
    {
        std::vector<float> v = std::vector<float> (kHistLen, kGap);
        int pos = 0, count = 0;
        void push (float x) { v[(size_t) pos] = x; pos = (pos + 1) % kHistLen; count = std::min (count + 1, kHistLen); }
        float at (int back) const { return v[(size_t) ((pos - 1 - back + 2 * kHistLen) % kHistLen)]; } // 0 = newest
    };
    TimeHist loudI[2], loudS[2], loudM[2], psr[2];
public:
    double psrHistSeconds = 60.0;   // 0 = fit
private:
    long long psrAbove[2] {}, psrTotal[2] {};

    static juce::String noteName (double hz)
    {
        if (hz <= 0) return {};
        const int midi = (int) std::lround (69.0 + 12.0 * std::log2 (hz / 440.0));
        static const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        return juce::String (names[((midi % 12) + 12) % 12]) + juce::String (midi / 12 - 1);
    }

    bool isMonitored (int s) const { return (s == 1) == proc.isMonitoringB(); }

    int edgeDrag = 0;   // 1 = low edge, 2 = high edge of the listening filter
    bool srcDrag = false;
    double srcAnchorHz = 0;

    void paintSourcesRange (juce::Graphics& g, juce::Rectangle<float> r)
    {
        const double lo = juce::jmax (srcLoHz, axisLo()), hi = juce::jmin (srcHiHz, axisHi());
        if (hi <= lo) return;
        const float x0 = xForFreq (lo, r), x1 = xForFreq (hi, r);
        const auto c = Theme::loop;
        g.setColour (c.withAlpha (0.10f));
        g.fillRect (juce::Rectangle<float>::leftTopRightBottom (x0, r.getY(), x1, r.getBottom()));
        g.setColour (c.withAlpha (0.75f));
        const float dash[] = { 4.0f, 3.0f };
        g.drawDashedLine ({ x0, r.getY(), x0, r.getBottom() }, dash, 2, 1.2f);
        g.drawDashedLine ({ x1, r.getY(), x1, r.getBottom() }, dash, 2, 1.2f);
        g.setFont (Theme::font (11.5f, true));
        auto box = juce::Rectangle<float> (0.5f * (x0 + x1) - 80, r.getY() + 4, 160, 16).constrainedWithin (r);
        g.drawText ("Sources: " + Theme::formatHz (srcLoHz) + " - " + Theme::formatHz (srcHiHz), box, juce::Justification::centred);
    }

    // which edge of the (switched-on) listening filter is under the mouse: 0 none, 1 low, 2 high
    int filterEdgeAt (juce::Point<float> p) const
    {
        if (proc.apvts.getRawParameterValue (ParamIDs::filterOn)->load() < 0.5f) return 0;
        auto r = areaAt (p);
        if (r.isEmpty()) return 0;
        const auto e = currentFilterRange (proc.apvts);
        const bool vertical = page == Page::StereoImage;
        auto pos = [&] (double f) { return vertical ? yForFreq (f, r) : xForFreq (f, r); };
        const float c = vertical ? p.y : p.x;
        if (e.lowHz > axisLo() && e.lowHz < axisHi() && std::abs (c - pos (e.lowHz)) < 6.0f) return 1;
        if (e.highHz > axisLo() && e.highHz < axisHi() && std::abs (c - pos (e.highHz)) < 6.0f) return 2;
        return 0;
    }

    struct GraphArea { juce::Rectangle<float> area; std::vector<int> streams; };

    juce::Colour colourFor (int s) const { return s == 0 ? Theme::streamA : Theme::streamB; }

    float currentTrackMatch()
    {
        if (auto t = proc.getTrack (proc.getSelectedIndex())) return proc.getTrackMatch (*t);
        return 0.0f;
    }

    bool anyActive() const { return analyser.result (0).active || analyser.result (1).active; }

    std::vector<GraphArea> graphAreas() const
    {
        auto r = page == Page::StereoImage
                   ? getLocalBounds().toFloat().reduced (12, 8).withTrimmedRight (34).withTrimmedBottom (46) // freq labels right, balance meter below
                   : page == Page::Correlation && ! corrHistory
                   ? getLocalBounds().toFloat().reduced (36, 10).withTrimmedBottom (14).withTrimmedRight (6)   // full-band meter at the right
                   : getLocalBounds().toFloat().reduced (36, 10).withTrimmedBottom (14).withTrimmedRight (-24);
        std::vector<int> visible;
        if (showA) visible.push_back (0);
        if (showB) visible.push_back (1);
        if (layout == Layout::Single)
            return { { r, { proc.isMonitoringB() ? 1 : 0 } } };
        if (layout == Layout::Dual)
        {
            const float gap = page == Page::StereoImage ? 46.0f : page == Page::Correlation && ! corrHistory ? 50.0f : 12.0f;
            auto left = r.removeFromLeft (r.getWidth() * 0.5f - gap * 0.5f);
            r.removeFromLeft (gap);
            return { { left, { 0 } }, { r, { 1 } } };
        }
        return { { r, visible } };
    }

    juce::Rectangle<float> areaAt (juce::Point<float> p) const
    {
        for (auto& a : graphAreas()) if (a.area.withY (0).withHeight ((float) getHeight()).contains (p)) return a.area;
        return {};
    }

    // ---- Stereo Image: frequency runs bottom (low) to top (high) ----
    float yForFreq (double f, juce::Rectangle<float> r) const
    {
        const auto [lo, hi] = zoomRange();
        const double t = std::log (juce::jlimit (lo, hi, f) / lo) / std::log (hi / lo);
        return r.getBottom() - r.getHeight() * (float) t;
    }
    double freqForY (float y, juce::Rectangle<float> r) const
    {
        const auto [lo, hi] = zoomRange();
        const double t = juce::jlimit (0.0, 1.0, (double) ((r.getBottom() - y) / r.getHeight()));
        return lo * std::pow (hi / lo, t);
    }
    float xForPan (float v, juce::Rectangle<float> r) const
    {
        return r.getCentreX() + juce::jlimit (-1.0f, 1.0f, v / imageRange) * r.getWidth() * 0.5f;
    }
    double freqAt (juce::Point<float> p, juce::Rectangle<float> r) const
    {
        return page == Page::StereoImage ? freqForY (p.y, r) : freqForX (p.x, r);
    }

    void paintImage (juce::Graphics& g)
    {
        auto areas = graphAreas();
        const auto& bands = analyser.getBands();
        for (auto& a : areas)
        {
            auto r = a.area;
            g.setColour (Theme::bg);
            g.fillRect (r);

            // grid: frequency lines (labels on the right), pan lines
            g.setFont (Theme::font (11.0f));
            for (double f : { 20.0, 30.0, 50.0, 70.0, 100.0, 200.0, 300.0, 500.0, 700.0, 1000.0, 2000.0, 3000.0, 5000.0, 7000.0, 10000.0, 20000.0 })
            {
                if (f < axisLo() - 1e-6 || f > axisHi() + 1e-6) continue;
                const float y = yForFreq (f, r);
                g.setColour (Theme::grid.withAlpha (0.7f));
                g.drawHorizontalLine ((int) y, r.getX(), r.getRight());
                g.setColour (Theme::textDim);
                const auto label = f >= 1000 ? juce::String ((int) (f / 1000)) + "k" : juce::String ((int) f);
                g.drawText (label, juce::Rectangle<float> (r.getRight() + 3, y - 7, 34, 14), juce::Justification::centredLeft);
            }
            for (float v : { -0.5f, 0.5f })
            {
                g.setColour (Theme::grid);
                const float x = r.getCentreX() + v * r.getWidth() * 0.5f;
                g.drawVerticalLine ((int) x, r.getY(), r.getBottom());
            }
            g.setColour (Theme::textDim.withAlpha (0.6f));
            g.drawVerticalLine ((int) r.getCentreX(), r.getY(), r.getBottom());

            for (int s : a.streams) paintImageStream (g, r, s, bands, a.streams.size() > 1);

            // filter band (horizontal)
            if (proc.apvts.getRawParameterValue (ParamIDs::filterOn)->load() > 0.5f)
            {
                const auto e = currentFilterRange (proc.apvts);
                const float y0 = e.highHz >= axisHi() ? r.getY() : yForFreq (e.highHz, r);
                const float y1 = e.lowHz <= axisLo() ? r.getBottom() : yForFreq (e.lowHz, r);
                g.setColour (Theme::filter.withAlpha (0.13f));
                g.fillRect (juce::Rectangle<float>::leftTopRightBottom (r.getX(), y0, r.getRight(), y1));
                g.setColour (Theme::filter.withAlpha (0.8f));
                if (e.highHz < axisHi()) g.drawHorizontalLine ((int) y0, r.getX(), r.getRight());
                if (e.lowHz > axisLo()) g.drawHorizontalLine ((int) y1, r.getX(), r.getRight());
                g.setFont (Theme::font (11.5f, true));
                g.drawText (filterRangeText (proc.apvts), juce::Rectangle<float> (r.getX() + 6, y0 + 2, 160, 15), juce::Justification::centredLeft);
            }

            // labels
            g.setColour (Theme::textDim);
            g.setFont (Theme::font (11.0f));
            auto lab = juce::Rectangle<float> (r.getX(), r.getBottom() + 2, r.getWidth(), 13);
            g.drawText ("LEFT", lab, juce::Justification::centredLeft);
            g.drawText ("0", lab, juce::Justification::centred);
            g.drawText ("RIGHT", lab, juce::Justification::centredRight);
            if (imageRange < 0.99f)
            {
                g.drawText (juce::String ((int) std::lround (imageRange * 100)) + "%", lab.withTrimmedLeft (34), juce::Justification::centredLeft);
                g.drawText (juce::String ((int) std::lround (imageRange * 100)) + "%", lab.withTrimmedRight (40), juce::Justification::centredRight);
            }
            if (areas.size() > 1)
            {
                g.setColour (colourFor (a.streams[0]));
                g.setFont (Theme::font (13.0f, true));
                g.drawText (a.streams[0] == 0 ? "A  Mix" : "B  Reference", r.reduced (8, 4).removeFromTop (18), juce::Justification::topLeft);
            }

            // overall balance meter
            auto meter = juce::Rectangle<float> (r.getX(), r.getBottom() + 18, r.getWidth(), 22);
            g.setColour (Theme::bg);
            g.fillRoundedRectangle (meter, 3);
            g.setColour (Theme::grid);
            g.drawVerticalLine ((int) meter.getCentreX(), meter.getY(), meter.getBottom());
            const float laneH = meter.getHeight() / (float) a.streams.size();
            for (size_t k = 0; k < a.streams.size(); ++k)
            {
                const int s = a.streams[k];
                const auto& res = analyser.result (s);
                auto lane = meter.withHeight (laneH).translated (0, laneH * (float) k).reduced (0, 2);
                const float bx = xForPan (res.totalBalance, lane);
                const float half = res.totalWidth / imageRange * lane.getWidth() * 0.5f;
                g.setColour (colourFor (s).withAlpha (res.active ? 0.30f : 0.12f));
                g.fillRect (juce::Rectangle<float>::leftTopRightBottom (std::max (lane.getX(), bx - half), lane.getY(), std::min (lane.getRight(), bx + half), lane.getBottom()));
                g.setColour (colourFor (s).withAlpha (res.active ? 1.0f : 0.4f));
                g.fillRect (juce::Rectangle<float> (bx - 1.5f, lane.getY(), 3.0f, lane.getHeight()));
            }
        }
        paintImageCrosshair (g, areas);

        if (! anyActive())
        {
            g.setColour (Theme::textDim);
            g.setFont (Theme::font (14.0f));
            g.drawText ("Press play in Ableton (or Play in Manual mode) to analyse", getLocalBounds(), juce::Justification::centred);
        }
    }

    // Mirrored width spread around each band's left/right position, a held outer envelope, and the balance line.
    void paintImageStream (juce::Graphics& g, juce::Rectangle<float> r, int s, const std::vector<refdeck::Band>& bands, bool layered)
    {
        const auto& res = analyser.result (s);
        if (res.balance.size() != bands.size() || bands.empty()) return;
        const auto col = colourFor (s);
        const float act = res.active ? 1.0f : 0.35f;
        // quiet bands fade out so noise floor doesn't paint a wide image
        auto levelAlpha = [&res] (size_t b) { return juce::jlimit (0.0f, 1.0f, juce::jmap (res.spectrumDb[b], -84.0f, -48.0f, 0.0f, 1.0f)); };

        g.saveState();
        g.reduceClipRegion (r.toNearestInt());
        const bool plot = analyser.getStyle() == refdeck::GraphStyle::Plot;
        auto inZoom = [this] (const refdeck::Band& b) { return b.hi >= axisLo() && b.lo <= axisHi(); };

        if (plot)
        {
            auto spreadPath = [&] (const std::vector<float>& width)
            {
                juce::Path p; bool started = false;
                std::vector<juce::Point<float>> leftSide;
                for (size_t b = 0; b < bands.size(); ++b)
                {
                    if (! inZoom (bands[b])) continue;
                    const float y = yForFreq (bands[b].centre, r);
                    const float w = width[b] * levelAlpha (b);
                    const float xr = xForPan (res.balance[b] + w, r), xl = xForPan (res.balance[b] - w, r);
                    if (! started) { p.startNewSubPath (xr, y); started = true; } else p.lineTo (xr, y);
                    leftSide.push_back ({ xl, y });
                }
                for (auto it = leftSide.rbegin(); it != leftSide.rend(); ++it) p.lineTo (*it);
                p.closeSubPath();
                return p;
            };
            g.setColour (col.withAlpha ((layered ? 0.10f : 0.16f) * act));
            g.fillPath (spreadPath (res.widthPeak));
            g.setColour (col.withAlpha ((layered ? 0.22f : 0.38f) * act));
            g.fillPath (spreadPath (res.width));

            juce::Path line; bool started = false;
            for (size_t b = 0; b < bands.size(); ++b)
            {
                if (! inZoom (bands[b])) continue;
                const float x = xForPan (res.balance[b], r), y = yForFreq (bands[b].centre, r);
                if (! started) { line.startNewSubPath (x, y); started = true; } else line.lineTo (x, y);
            }
            g.setColour (col.brighter (0.3f).withAlpha (act));
            g.strokePath (line, juce::PathStrokeType (1.5f));
        }
        else
        {
            for (size_t b = 0; b < bands.size(); ++b)
            {
                if (! inZoom (bands[b])) continue;
                const float y0 = yForFreq (bands[b].hi, r) + 1, y1 = yForFreq (bands[b].lo, r) - 1;
                const float la = levelAlpha (b);
                auto span = [&] (float w) { return juce::Rectangle<float>::leftTopRightBottom (xForPan (res.balance[b] - w * la, r), y0, xForPan (res.balance[b] + w * la, r), y1); };
                g.setColour (col.withAlpha (0.14f * act)); g.fillRect (span (res.widthPeak[b]));
                g.setColour (col.withAlpha (0.45f * act)); g.fillRect (span (res.width[b]));
                g.setColour (col.brighter (0.3f).withAlpha (act));
                g.fillRect (juce::Rectangle<float> (xForPan (res.balance[b], r) - 1.5f, y0, 3.0f, y1 - y0));
            }
        }
        g.restoreState();
    }

    void paintImageCrosshair (juce::Graphics& g, const std::vector<GraphArea>& areas)
    {
        if (hover.x < 0) return;
        for (auto& a : areas)
        {
            auto r = a.area;
            if (! r.contains (hover)) continue;
            g.setColour (Theme::text.withAlpha (0.35f));
            g.drawHorizontalLine ((int) hover.y, r.getX(), r.getRight());
            const double f = freqForY (hover.y, r);
            const auto& bands = analyser.getBands();
            size_t best = 0; double bestD = 1e9;
            for (size_t b = 0; b < bands.size(); ++b)
            {
                const double d = std::abs (std::log (bands[b].centre / f));
                if (d < bestD) { bestD = d; best = b; }
            }
            juce::StringArray lines;
            lines.add (Theme::formatHz (f) + "   " + noteName (f));
            for (int s : a.streams)
            {
                const auto& res = analyser.result (s);
                if (best >= res.balance.size()) continue;
                const float bal = res.balance[best];
                const juce::String pos = std::abs (bal) < 0.02f ? "centre" : juce::String ((int) std::lround (std::abs (bal) * 100)) + (bal < 0 ? "% L" : "% R");
                lines.add (juce::String (s == 0 ? "A " : "B ") + pos + ", width " + juce::String ((int) std::lround (res.width[best] * 100)) + "%");
            }
            const float w = 168, h = 16.0f * lines.size() + 6;
            auto box = juce::Rectangle<float> (hover.x + 12, hover.y - h - 6, w, h);
            if (box.getRight() > r.getRight()) box.setX (hover.x - 12 - w);
            if (box.getY() < r.getY()) box.setY (hover.y + 8);
            g.setColour (Theme::panel.withAlpha (0.92f));
            g.fillRoundedRectangle (box, 4);
            g.setFont (Theme::font (12.0f));
            for (int i = 0; i < lines.size(); ++i)
            {
                g.setColour (i == 0 ? Theme::text : (lines[i].startsWith ("A") ? Theme::streamA : Theme::streamB));
                g.drawText (lines[i], box.reduced (6, 3).withHeight (16).translated (0, 16.0f * i), juce::Justification::centredLeft);
            }
        }
    }

    // horizontal frequency axis; the Correlation page follows the Lo/Hi zoom
    // Frequency range shown on the graphs: the Lo/Hi zoom, or (Link) the listening filter's band plus half an octave
    std::pair<double, double> zoomRange() const
    {
        if (zoomLink && proc.apvts.getRawParameterValue (ParamIDs::filterOn)->load() > 0.5f)
        {
            const auto e = currentFilterRange (proc.apvts);
            double lo = juce::jlimit (20.0, 20000.0, e.lowHz / std::sqrt (2.0)), hi = juce::jlimit (20.0, 20000.0, e.highHz * std::sqrt (2.0));
            if (hi < lo * 2.0) { const double c = std::sqrt (lo * hi); lo = std::max (20.0, c / std::sqrt (2.0)); hi = std::min (20000.0, lo * 2.0); }
            return { lo, hi };
        }
        return { zoomLoHz, zoomHiHz };
    }
    double axisLo() const { return zoomRange().first; }
    double axisHi() const { return zoomRange().second; }
    float xForFreq (double f, juce::Rectangle<float> r) const
    {
        const double lo = axisLo(), hi = axisHi();
        return r.getX() + r.getWidth() * (float) (std::log (juce::jlimit (lo, hi, f) / lo) / std::log (hi / lo));
    }
    double freqForX (float x, juce::Rectangle<float> r) const
    {
        const double t = juce::jlimit (0.0, 1.0, (double) ((x - r.getX()) / r.getWidth()));
        return axisLo() * std::pow (axisHi() / axisLo(), t);
    }

    // value range of the current page
    void pageRange (float& lo, float& hi) const
    {
        switch (page)
        {
            case Page::Spectrum:    lo = topDb - rangeDb; hi = topDb; break;
            case Page::Stereo:      lo = 0.0f; hi = 100.0f; break;
            case Page::Correlation: lo = -1.0f; hi = 1.0f; break;
            case Page::Dynamics:    lo = 0.0f; hi = 24.0f; break;
            case Page::Loudness:
            case Page::Playback:
            case Page::StereoImage:
            default:                lo = 0; hi = 1; break;
        }
    }

    float valueFor (const Analyser::StreamResult& res, size_t b) const
    {
        switch (page)
        {
            case Page::Spectrum:    return showAvg ? res.specAvg[b] : showPeak ? res.specPeak[b] : res.specHold[b];
            case Page::Stereo:      return res.width[b] * 100.0f;
            case Page::Correlation: return res.correlation[b];
            case Page::Dynamics:    return res.dynamicsDb[b];
            case Page::Loudness:
            case Page::Playback:
            case Page::StereoImage:
            default:                return 0.0f;
        }
    }

    juce::String formatValue (float v) const
    {
        switch (page)
        {
            case Page::Spectrum:    return juce::String (v, 1) + " dB";
            case Page::Stereo:      return juce::String (juce::roundToInt (v)) + "% side";
            case Page::Correlation: return (v >= 0 ? "+" : "") + juce::String (v, 2) + (v < 0 ? "  out of phase" : "");
            case Page::Dynamics:    return juce::String (v, 1) + " dB";
            case Page::Loudness:
            case Page::Playback:
            case Page::StereoImage:
            default:                return {};
        }
    }

    float yFor (float v, juce::Rectangle<float> r) const
    {
        float lo, hi; pageRange (lo, hi);
        return juce::jmap (juce::jlimit (lo, hi, v), lo, hi, r.getBottom(), r.getY());
    }

    void paintGrid (juce::Graphics& g, juce::Rectangle<float> r)
    {
        g.setColour (Theme::bg);
        g.fillRect (r);
        g.setFont (Theme::font (11.0f));
        const bool zoomed = axisHi() / axisLo() < 200.0;
        for (double f : { 20.0, 30.0, 50.0, 70.0, 100.0, 200.0, 300.0, 500.0, 700.0, 1000.0, 2000.0, 3000.0, 5000.0, 7000.0, 10000.0, 20000.0 })
        {
            const bool minor = f == 30.0 || f == 70.0 || f == 300.0 || f == 700.0 || f == 3000.0 || f == 7000.0;
            if ((minor && ! zoomed) || f < axisLo() - 1e-6 || f > axisHi() + 1e-6) continue;
            const float x = xForFreq (f, r);
            g.setColour (Theme::grid);
            g.drawVerticalLine ((int) x, r.getY(), r.getBottom());
            g.setColour (Theme::textDim);
            const auto label = f >= 1000 ? juce::String ((int) (f / 1000)) + "k" : juce::String ((int) f);
            g.drawText (label, juce::Rectangle<float> (x - 20, r.getBottom() + 1, 40, 13), juce::Justification::centred);
        }
        float lo, hi; pageRange (lo, hi);
        const float step = page == Page::Spectrum ? (rangeDb > 60 ? 12.0f : 6.0f)
                         : page == Page::Stereo ? 25.0f : page == Page::Correlation ? 0.5f : 6.0f;
        for (float v = hi; v >= lo - 1e-4f; v -= step)
        {
            const float y = yFor (v, r);
            g.setColour (std::abs (v) < 1e-4f && page == Page::Correlation ? Theme::textDim.withAlpha (0.6f) : Theme::grid);
            g.drawHorizontalLine ((int) y, r.getX(), r.getRight());
            g.setColour (Theme::textDim);
            const auto txt = page == Page::Correlation ? juce::String (v, 1) : juce::String ((int) std::lround (v));
            g.drawText (txt, juce::Rectangle<float> (r.getX() - 34, y - 7, 30, 14), juce::Justification::centredRight);
        }
    }

    void paintStream (juce::Graphics& g, juce::Rectangle<float> r, int s)
    {
        const auto& res = analyser.result (s);
        const auto& bands = analyser.getBands();
        if (res.spectrumDb.size() != bands.size()) return;
        const auto col = colourFor (s);
        const bool layered = layout == Layout::Layered && showA && showB;
        float lo, hi; pageRange (lo, hi);
        const float baseV = page == Page::Correlation ? 0.0f : lo;
        const float baseY = yFor (baseV, r);
        const bool both = layered && showA && showB;
        const float emph = both ? (isMonitored (s) ? 1.0f : 0.5f) : 1.0f;      // the stream you're hearing is bolder
        const float stroke = both && isMonitored (s) ? 2.2f : 1.6f;
        const float alpha = (res.active ? 1.0f : 0.35f) * emph;
        if (page == Page::Correlation) { paintCorrStream (g, r, s, layered); return; }
        if (page == Page::Spectrum) { paintSpectrumStream (g, r, s, layered, alpha, stroke, baseY); return; }

        g.saveState();
        g.reduceClipRegion (r.toNearestInt());
        if (analyser.getStyle() == refdeck::GraphStyle::Plot)
        {
            juce::Path line;
            for (size_t b = 0; b < bands.size(); ++b)
            {
                const float x = xForFreq (bands[b].centre, r), y = yFor (valueFor (res, b), r);
                if (b == 0) line.startNewSubPath (x, y); else line.lineTo (x, y);
            }
            juce::Path fill (line);
            fill.lineTo (r.getRight(), baseY); fill.lineTo (r.getX(), baseY); fill.closeSubPath();
            g.setColour (col.withAlpha ((layered ? 0.12f : 0.22f) * alpha));
            g.fillPath (fill);
            g.setColour (col.withAlpha (alpha));
            g.strokePath (line, juce::PathStrokeType (stroke));
        }
        else
        {
            for (size_t b = 0; b < bands.size(); ++b)
            {
                if (bands[b].hi < axisLo() || bands[b].lo > axisHi()) continue;
                float x0 = xForFreq (bands[b].lo, r) + 1, x1 = xForFreq (bands[b].hi, r) - 1;
                if (layered) { const float mid = 0.5f * (x0 + x1); if (s == 0) x1 = mid; else x0 = mid; }
                const float y = yFor (valueFor (res, b), r);
                auto bar = juce::Rectangle<float>::leftTopRightBottom (x0, std::min (y, baseY), x1, std::max (y, baseY));
                g.setColour (col.withAlpha (0.55f * alpha));
                g.fillRect (bar);
                g.setColour (col.withAlpha (alpha));
                g.drawHorizontalLine ((int) y, x0, x1);
            }
            if (analyser.getStyle() == refdeck::GraphStyle::MultiBand)
            {
                g.setColour (Theme::textDim);
                g.setFont (Theme::font (11.0f));
                for (size_t b = 0; b < bands.size(); ++b)
                    g.drawText (refdeck::multiBandName ((int) b),
                                juce::Rectangle<float>::leftTopRightBottom (xForFreq (bands[b].lo, r), r.getY() + 4, xForFreq (bands[b].hi, r), r.getY() + 18),
                                juce::Justification::centred);
            }
        }
        g.restoreState();
    }

    // ---- Spectrum: average (filled), peak (thin line) and hold (dotted) ----
    void paintSpectrumStream (juce::Graphics& g, juce::Rectangle<float> r, int s, bool layered, float alpha, float stroke, float baseY)
    {
        const auto& res = analyser.result (s);
        const auto& bands = analyser.getBands();
        if (res.specAvg.size() != bands.size()) return;
        const auto col = colourFor (s);
        auto inZoom = [this] (const refdeck::Band& b) { return b.hi >= axisLo() && b.lo <= axisHi(); };
        g.saveState();
        g.reduceClipRegion (r.toNearestInt());
        if (analyser.getStyle() == refdeck::GraphStyle::Plot)
        {
            auto pathOf = [&] (const std::vector<float>& v)
            {
                juce::Path p; bool started = false;
                for (size_t b = 0; b < bands.size(); ++b)
                {
                    if (! inZoom (bands[b])) continue;
                    const juce::Point<float> pt (xForFreq (bands[b].centre, r), yFor (v[b], r));
                    if (! started) { p.startNewSubPath (pt); started = true; } else p.lineTo (pt);
                }
                return p;
            };
            if (showAvg)
            {
                auto line = pathOf (res.specAvg);
                juce::Path fill (line);
                fill.lineTo (r.getRight(), baseY); fill.lineTo (r.getX(), baseY); fill.closeSubPath();
                g.setColour (col.withAlpha ((layered ? 0.12f : 0.22f) * alpha));
                g.fillPath (fill);
                g.setColour (col.withAlpha (alpha));
                g.strokePath (line, juce::PathStrokeType (stroke));
            }
            if (showPeak)
            {
                g.setColour (col.brighter (0.3f).withAlpha (0.55f * alpha));
                g.strokePath (pathOf (res.specPeak), juce::PathStrokeType (1.0f));
            }
            if (showHold)
            {
                juce::Path dashed;
                const float dashes[] = { 3.0f, 3.0f };
                juce::PathStrokeType (1.2f).createDashedStroke (dashed, pathOf (res.specHold), dashes, 2);
                g.setColour (col.brighter (0.5f).withAlpha (0.8f * alpha));
                g.fillPath (dashed);
            }
        }
        else
        {
            for (size_t b = 0; b < bands.size(); ++b)
            {
                if (! inZoom (bands[b])) continue;
                float x0 = xForFreq (bands[b].lo, r) + 1, x1 = xForFreq (bands[b].hi, r) - 1;
                if (layered) { const float mid = 0.5f * (x0 + x1); if (s == 0) x1 = mid; else x0 = mid; }
                if (showAvg)
                {
                    const float y = yFor (res.specAvg[b], r);
                    g.setColour (col.withAlpha (0.55f * alpha));
                    g.fillRect (juce::Rectangle<float>::leftTopRightBottom (x0, std::min (y, baseY), x1, std::max (y, baseY)));
                    g.setColour (col.withAlpha (alpha));
                    g.drawHorizontalLine ((int) y, x0, x1);
                }
                if (showPeak)
                {
                    g.setColour (col.brighter (0.3f).withAlpha (0.7f * alpha));
                    g.fillRect (x0, yFor (res.specPeak[b], r) - 1.0f, x1 - x0, 2.0f);
                }
                if (showHold)
                {
                    g.setColour (col.brighter (0.6f).withAlpha (alpha));
                    g.fillRect (x0, yFor (res.specHold[b], r) - 1.5f, x1 - x0, 3.0f);
                }
            }
            if (analyser.getStyle() == refdeck::GraphStyle::MultiBand)
            {
                g.setColour (Theme::textDim);
                g.setFont (Theme::font (11.0f));
                for (size_t b = 0; b < bands.size(); ++b)
                    g.drawText (refdeck::multiBandName ((int) b),
                                juce::Rectangle<float>::leftTopRightBottom (xForFreq (bands[b].lo, r), r.getY() + 4, xForFreq (bands[b].hi, r), r.getY() + 18),
                                juce::Justification::centred);
            }
        }
        g.restoreState();
        if (s == 1 || ! showB)
        {
            if (showAvg && analyser.isAverageInfinite())
            {
                g.setColour (Theme::textDim); g.setFont (Theme::font (11.0f));
                g.drawText ("Average: whole song, " + Theme::formatTime (std::max (analyser.result (0).averagedSeconds, analyser.result (1).averagedSeconds))
                                .upToLastOccurrenceOf (".", false, false) + " so far",
                            r.reduced (8, 4).removeFromBottom (16), juce::Justification::bottomRight);
            }
        }
    }

    void paintFrozen (juce::Graphics& g)
    {
        if (! frozen) return;
        auto badge = juce::Rectangle<float> ((float) getWidth() - 96, 12, 82, 20);
        g.setColour (Theme::cue.withAlpha (0.85f)); g.fillRoundedRectangle (badge, 4);
        g.setColour (Theme::bg); g.setFont (Theme::font (12.0f, true));
        g.drawText ("PAUSED", badge, juce::Justification::centred);
    }

    // ---- Dynamics (PSR): big numbers, description, % above target, history with the target line ----
    static juce::String psrDescription (float v)
    {
        if (v >= 14.0f) return "Very open and dynamic";
        if (v >= 12.0f) return "Dynamic: typical mix-down";
        if (v >= 9.0f)  return "Moderately compressed";
        if (v >= 7.0f)  return "Loud master that keeps some punch";
        if (v >= 5.0f)  return "Very loud: dense club master";
        return "Heavily squashed";
    }

    void paintDynamics (juce::Graphics& g)
    {
        auto r = getLocalBounds().reduced (14);
        std::vector<int> streams;
        if (layout == Layout::Single) streams.push_back (proc.isMonitoringB() ? 1 : 0);
        else { if (showA) streams.push_back (0); if (showB) streams.push_back (1); }
        auto top = r.removeFromTop (juce::jmin (150, r.getHeight() / 3));
        const float colW = top.getWidth() / (float) std::max<size_t> (1, streams.size());
        for (size_t k = 0; k < streams.size(); ++k)
        {
            const int s = streams[k];
            auto c = top.toFloat().withX (top.getX() + colW * (float) k).withWidth (colW - (k + 1 < streams.size() ? 10.0f : 0.0f));
            g.setColour (Theme::bg); g.fillRoundedRectangle (c, 6);
            c = c.reduced (14, 10);
            const float now = psr[s].count > 0 ? psr[s].at (0) : kGap;
            const bool live = now > kGap + 1.0f;
            g.setColour (colourFor (s)); g.setFont (Theme::font (14.0f, true));
            g.drawText (juce::String (s == 0 ? "A  Mix" : "B  Reference") + (postFilter ? "  (filtered band)" : ""), c.removeFromTop (20), juce::Justification::left);
            g.setColour (live && now < psrTarget ? Theme::warn : Theme::text);
            g.setFont (Theme::font (40.0f, true));
            auto numRow = c.removeFromTop (48);
            g.drawText (live ? juce::String (now, 1) : juce::String ("--"), numRow.removeFromLeft (numRow.getWidth() * 0.45f), juce::Justification::left);
            g.setFont (Theme::font (13.0f)); g.setColour (Theme::textDim);
            g.drawText ("PSR (dB)", numRow, juce::Justification::bottomLeft);
            g.setColour (Theme::text); g.setFont (Theme::font (14.0f));
            g.drawText (live ? psrDescription (now) : juce::String ("Waiting for audio"), c.removeFromTop (20), juce::Justification::left);
            g.setColour (Theme::textDim); g.setFont (Theme::font (13.0f));
            const juce::String pct = psrTotal[s] > 0 ? juce::String (juce::roundToInt (100.0 * (double) psrAbove[s] / (double) psrTotal[s])) + "%" : juce::String ("--");
            g.drawText (pct + " of the time at or above the target (" + juce::String (juce::roundToInt (psrTarget)) + ")", c.removeFromTop (20), juce::Justification::left);
        }

        // history graph
        r.removeFromTop (12);
        auto hr = r.toFloat().reduced (30, 4).withTrimmedBottom (12).withTrimmedRight (-24);
        g.setColour (Theme::bg); g.fillRect (hr);
        const double rate = analyser.tickRate();
        int maxCount = 1;
        for (int s : streams) maxCount = std::max (maxCount, psr[s].count);
        const int window = psrHistSeconds > 0 ? (int) (psrHistSeconds * rate) : std::max ((int) (10 * rate), maxCount);
        float lo = 0.0f, hi = 20.0f;
        if (autoScale)
        {
            float mn = 1e9f, mx = -1e9f;
            for (int s : streams)
                for (int i = 0; i < std::min (window, psr[s].count); ++i) { const float v = psr[s].at (i); if (v > kGap + 1.0f) { mn = std::min (mn, v); mx = std::max (mx, v); } }
            if (mx > mn) { lo = std::max (0.0f, std::floor (std::min (mn, psrTarget) - 1.0f)); hi = std::ceil (std::max (mx, psrTarget) + 1.0f); }
        }
        auto yOf = [&] (float v) { return juce::jmap (juce::jlimit (lo, hi, v), lo, hi, hr.getBottom(), hr.getY()); };
        g.setFont (Theme::font (11.0f));
        const float step = hi - lo > 12 ? 4.0f : 2.0f;
        for (float v = lo; v <= hi + 1e-3f; v += step)
        {
            g.setColour (Theme::grid); g.drawHorizontalLine ((int) yOf (v), hr.getX(), hr.getRight());
            g.setColour (Theme::textDim); g.drawText (juce::String ((int) v), juce::Rectangle<float> (hr.getX() - 30, yOf (v) - 7, 26, 14), juce::Justification::centredRight);
        }
        paintTimeAxis (g, hr, window / rate);
        // below target = more compressed than you want
        g.setColour (Theme::warn.withAlpha (0.08f));
        g.fillRect (hr.withTop (yOf (psrTarget)));
        g.setColour (Theme::warn.withAlpha (0.9f));
        g.drawHorizontalLine ((int) yOf (psrTarget), hr.getX(), hr.getRight());
        for (int s : streams) drawHistory (g, hr, psr[s], window, colourFor (s), yOf, isMonitored (s) ? 1.8f : 1.3f);
        g.setColour (Theme::textDim); g.setFont (Theme::font (12.0f));
        g.drawText ("PSR over time (short-term peak to loudness). Red line = target " + juce::String (juce::roundToInt (psrTarget))
                        + ": below it the audio is more compressed than the target", hr.reduced (6, 2), juce::Justification::topLeft);
    }

    template <typename YFn>
    void drawHistory (juce::Graphics& g, juce::Rectangle<float> hr, const TimeHist& h, int window, juce::Colour col, YFn yOf, float width)
    {
        const int n = std::min (h.count, window);
        juce::Path p; bool started = false;
        for (int i = n - 1; i >= 0; --i)
        {
            const float v = h.at (i);
            if (v <= kGap + 1.0f) { started = false; continue; }
            const float x = hr.getRight() - (float) i / (float) std::max (1, window - 1) * hr.getWidth();
            const float y = yOf (v);
            if (! started) { p.startNewSubPath (x, y); started = true; } else p.lineTo (x, y);
        }
        g.setColour (col); g.strokePath (p, juce::PathStrokeType (width));
    }

    void paintTimeAxis (juce::Graphics& g, juce::Rectangle<float> hr, double windowSec)
    {
        const double step = windowSec <= 15 ? 2 : windowSec <= 40 ? 5 : windowSec <= 90 ? 10 : windowSec <= 240 ? 30 : 60;
        g.setFont (Theme::font (11.0f));
        for (double t = 0; t <= windowSec + 1e-6; t += step)
        {
            const float x = hr.getRight() - (float) (t / windowSec) * hr.getWidth();
            g.setColour (Theme::grid); g.drawVerticalLine ((int) x, hr.getY(), hr.getBottom());
            g.setColour (Theme::textDim);
            g.drawText (t == 0 ? juce::String ("now") : "-" + Theme::formatTime (t).upToLastOccurrenceOf (".", false, false),
                        juce::Rectangle<float> (x - 24, hr.getBottom() + 1, 48, 13), juce::Justification::centred);
        }
    }

    // ---- Correlation: held min/max range (stream colour above 0, red below), average line, red where negative ----
    void paintCorrStream (juce::Graphics& g, juce::Rectangle<float> r, int s, bool layered)
    {
        const auto& res = analyser.result (s);
        const auto& bands = analyser.getBands();
        if (res.corrMin.size() != bands.size() || bands.empty()) return;
        const auto col = colourFor (s);
        const float act = res.active ? 1.0f : 0.35f;
        const float zeroY = yFor (0.0f, r);
        auto inZoom = [this] (const refdeck::Band& b) { return b.hi >= axisLo() && b.lo <= axisHi(); };

        g.saveState();
        g.reduceClipRegion (r.toNearestInt());
        auto aboveZero = r.withBottom (zeroY), belowZero = r.withTop (zeroY);

        if (analyser.getStyle() == refdeck::GraphStyle::Plot)
        {
            if (corrShowRange)
            {
                juce::Path env; bool started = false;
                std::vector<juce::Point<float>> lower;
                for (size_t b = 0; b < bands.size(); ++b)
                {
                    if (! inZoom (bands[b])) continue;
                    const float x = xForFreq (bands[b].centre, r);
                    const juce::Point<float> top (x, yFor (res.corrMax[b], r));
                    if (! started) { env.startNewSubPath (top); started = true; } else env.lineTo (top);
                    lower.push_back ({ x, yFor (res.corrMin[b], r) });
                }
                for (auto it = lower.rbegin(); it != lower.rend(); ++it) env.lineTo (*it);
                env.closeSubPath();
                const float fa = (layered ? 0.22f : 0.40f) * act;
                { g.saveState(); g.reduceClipRegion (aboveZero.toNearestInt());
                  g.setGradientFill (juce::ColourGradient (col.withAlpha (fa), 0, r.getY(), col.withAlpha (fa * 0.35f), 0, zeroY, false));
                  g.fillPath (env); g.restoreState(); }
                { g.saveState(); g.reduceClipRegion (belowZero.toNearestInt());
                  g.setGradientFill (juce::ColourGradient (Theme::warn.withAlpha (fa * 0.35f), 0, zeroY, Theme::warn.withAlpha (fa), 0, r.getBottom(), false));
                  g.fillPath (env); g.restoreState(); }
            }
            juce::Path line; bool started = false;
            for (size_t b = 0; b < bands.size(); ++b)
            {
                if (! inZoom (bands[b])) continue;
                const juce::Point<float> p (xForFreq (bands[b].centre, r), yFor (res.correlation[b], r));
                if (! started) { line.startNewSubPath (p); started = true; } else line.lineTo (p);
            }
            { g.saveState(); g.reduceClipRegion (aboveZero.expanded (0, 1).toNearestInt());
              g.setColour (col.brighter (0.35f).withAlpha (act)); g.strokePath (line, juce::PathStrokeType (1.7f)); g.restoreState(); }
            { g.saveState(); g.reduceClipRegion (belowZero.toNearestInt());
              g.setColour (Theme::warn.brighter (0.2f).withAlpha (act)); g.strokePath (line, juce::PathStrokeType (1.9f)); g.restoreState(); }
        }
        else
        {
            for (size_t b = 0; b < bands.size(); ++b)
            {
                if (! inZoom (bands[b])) continue;
                float x0 = xForFreq (bands[b].lo, r) + 1, x1 = xForFreq (bands[b].hi, r) - 1;
                if (layered) { const float mid = 0.5f * (x0 + x1); if (s == 0) x1 = mid; else x0 = mid; }
                if (corrShowRange)
                {
                    const float yMax = yFor (res.corrMax[b], r), yMin = yFor (res.corrMin[b], r);
                    g.setColour (col.withAlpha (0.22f * act));
                    if (yMax < zeroY) g.fillRect (juce::Rectangle<float>::leftTopRightBottom (x0, yMax, x1, std::min (zeroY, yMin)));
                    g.setColour (Theme::warn.withAlpha (0.30f * act));
                    if (yMin > zeroY) g.fillRect (juce::Rectangle<float>::leftTopRightBottom (x0, std::max (zeroY, yMax), x1, yMin));
                }
                const float v = res.correlation[b], y = yFor (v, r);
                const auto barCol = v < 0 ? Theme::warn : col;
                g.setColour (barCol.withAlpha (0.55f * act));
                g.fillRect (juce::Rectangle<float>::leftTopRightBottom (x0, std::min (y, zeroY), x1, std::max (y, zeroY)));
                g.setColour (barCol.withAlpha (act));
                g.drawHorizontalLine ((int) y, x0, x1);
            }
        }
        g.restoreState();
    }

    // Full-band correlation meter(s) at the right edge of a graph area
    void paintCorrMeters (juce::Graphics& g, juce::Rectangle<float> r, const std::vector<int>& streams)
    {
        auto strip = juce::Rectangle<float> (r.getRight() + 6, r.getY(), 26, r.getHeight());
        g.setColour (Theme::bg);
        g.fillRoundedRectangle (strip, 3);
        const float zeroY = yFor (0.0f, r);
        const float w = (strip.getWidth() - 4) / (float) std::max<size_t> (1, streams.size());
        for (size_t k = 0; k < streams.size(); ++k)
        {
            const auto& res = analyser.result (streams[k]);
            auto bar = juce::Rectangle<float> (strip.getX() + 2 + w * (float) k, strip.getY(), w - 1, strip.getHeight());
            const float act = res.active ? 1.0f : 0.35f;
            if (corrShowRange)
            {
                g.setColour (Theme::text.withAlpha (0.18f * act));
                g.fillRect (bar.withTop (yFor (res.totalCorrMax, r)).withBottom (yFor (res.totalCorrMin, r)));
            }
            const float v = res.totalCorrelation, y = yFor (v, r);
            g.setColour ((v < 0 ? Theme::warn : colourFor (streams[k])).withAlpha (0.85f * act));
            g.fillRect (bar.withTop (std::min (y, zeroY)).withBottom (std::max (y, zeroY)));
        }
        g.setColour (Theme::textDim);
        g.drawHorizontalLine ((int) zeroY, strip.getX(), strip.getRight());
        g.setFont (Theme::font (10.0f));
        g.drawText ("ALL", strip.withY (r.getBottom() + 1).withHeight (13), juce::Justification::centred);
    }

    // Full-band correlation over time
    void paintCorrHistory (juce::Graphics& g)
    {
        auto areas = graphAreas();
        const double rate = analyser.tickRate();
        for (auto& a : areas)
        {
            auto r = a.area;
            g.setColour (Theme::bg); g.fillRect (r);
            int maxCount = 1;
            for (int s : a.streams) maxCount = std::max (maxCount, analyser.correlationHistory (s).count);
            const int window = historySeconds > 0 ? (int) (historySeconds * rate) : std::max ((int) (10 * rate), maxCount);
            const double windowSec = window / rate;

            // grid
            g.setFont (Theme::font (11.0f));
            for (float v : { 1.0f, 0.5f, 0.0f, -0.5f, -1.0f })
            {
                const float y = yFor (v, r);
                g.setColour (v == 0.0f ? Theme::textDim.withAlpha (0.6f) : Theme::grid);
                g.drawHorizontalLine ((int) y, r.getX(), r.getRight());
                g.setColour (Theme::textDim);
                g.drawText (juce::String (v, 1), juce::Rectangle<float> (r.getX() - 34, y - 7, 30, 14), juce::Justification::centredRight);
            }
            const double step = windowSec <= 15 ? 2 : windowSec <= 40 ? 5 : windowSec <= 90 ? 10 : windowSec <= 240 ? 30 : 60;
            for (double t = 0; t <= windowSec + 1e-6; t += step)
            {
                const float x = r.getRight() - (float) (t / windowSec) * r.getWidth();
                g.setColour (Theme::grid); g.drawVerticalLine ((int) x, r.getY(), r.getBottom());
                g.setColour (Theme::textDim);
                g.drawText (t == 0 ? juce::String ("now") : "-" + Theme::formatTime (t).upToLastOccurrenceOf (".", false, false),
                            juce::Rectangle<float> (x - 24, r.getBottom() + 1, 48, 13), juce::Justification::centred);
            }
            g.setColour (Theme::warn.withAlpha (0.07f));
            g.fillRect (r.withTop (yFor (0.0f, r)));

            for (int s : a.streams)
            {
                const auto& h = analyser.correlationHistory (s);
                const int n = std::min (h.count, window);
                juce::Path above, below; bool started = false;
                juce::Path line;
                for (int i = 0; i < n; ++i)
                {
                    const int idx = (h.pos - n + i + Analyser::kHistoryLen) % Analyser::kHistoryLen;
                    const float v = h.v[(size_t) idx];
                    const float x = r.getRight() - (float) (n - 1 - i) / (float) std::max (1, window - 1) * r.getWidth();
                    if (v <= Analyser::kGap + 0.5f) { started = false; continue; }
                    const float y = yFor (v, r);
                    if (! started) { line.startNewSubPath (x, y); started = true; } else line.lineTo (x, y);
                }
                const float zeroY = yFor (0.0f, r);
                { g.saveState(); g.reduceClipRegion (r.withBottom (zeroY).expanded (0, 1).toNearestInt());
                  g.setColour (colourFor (s)); g.strokePath (line, juce::PathStrokeType (1.5f)); g.restoreState(); }
                { g.saveState(); g.reduceClipRegion (r.withTop (zeroY).toNearestInt());
                  g.setColour (Theme::warn); g.strokePath (line, juce::PathStrokeType (1.8f)); g.restoreState(); }
            }
            g.setColour (Theme::textDim);
            g.setFont (Theme::font (12.0f));
            g.drawText (juce::String ("Full-band correlation, ") + (historySeconds > 0 ? "last " + Theme::formatTime (historySeconds).upToLastOccurrenceOf (".", false, false)
                                                                                          : juce::String ("whole session (fit)")),
                        r.reduced (8, 4).removeFromTop (16), juce::Justification::topLeft);
            if (areas.size() > 1)
            {
                g.setColour (colourFor (a.streams[0])); g.setFont (Theme::font (13.0f, true));
                g.drawText (a.streams[0] == 0 ? "A  Mix" : "B  Reference", r.reduced (8, 4).removeFromTop (16), juce::Justification::topRight);
            }
        }
    }

    void paintFilter (juce::Graphics& g, juce::Rectangle<float> r)
    {
        if (proc.apvts.getRawParameterValue (ParamIDs::filterOn)->load() < 0.5f) return;
        const auto e = currentFilterRange (proc.apvts);
        const bool open0 = e.lowHz <= axisLo(), open1 = e.highHz >= axisHi();
        const float x0 = open0 ? r.getX() : xForFreq (e.lowHz, r), x1 = open1 ? r.getRight() : xForFreq (e.highHz, r);
        g.setColour (Theme::filter.withAlpha (0.13f));
        g.fillRect (juce::Rectangle<float>::leftTopRightBottom (x0, r.getY(), x1, r.getBottom()));
        g.setColour (Theme::filter.withAlpha (0.8f));
        if (! open0) g.drawVerticalLine ((int) x0, r.getY(), r.getBottom());
        if (! open1) g.drawVerticalLine ((int) x1, r.getY(), r.getBottom());
        const float cx = xForFreq (proc.apvts.getRawParameterValue (ParamIDs::filterFreq)->load(), r);
        g.fillEllipse (cx - 5, r.getY() + 3, 10, 10);
        g.setFont (Theme::font (11.5f, true));
        // label sits at the bottom of the band so it never collides with the crosshair readout
        auto box = juce::Rectangle<float> (0.5f * (x0 + x1) - 75, r.getBottom() - 20, 150, 16).constrainedWithin (r);
        g.drawText (filterRangeText (proc.apvts), box, juce::Justification::centred);
    }

    void paintCrosshair (juce::Graphics& g, const std::vector<GraphArea>& areas)
    {
        if (hover.x < 0) return;
        for (auto& a : areas)
        {
            auto r = a.area;
            if (hover.x < r.getX() || hover.x > r.getRight()) continue;
            g.setColour (Theme::text.withAlpha (0.35f));
            g.drawVerticalLine ((int) hover.x, r.getY(), r.getBottom());
            if (hover.y >= r.getY() && hover.y <= r.getBottom()) g.drawHorizontalLine ((int) hover.y, r.getX(), r.getRight());

            const double f = freqForX (hover.x, r);
            const auto& bands = analyser.getBands();
            size_t best = 0; double bestD = 1e9;
            for (size_t b = 0; b < bands.size(); ++b)
            {
                const double d = std::abs (std::log (bands[b].centre / f));
                if (d < bestD) { bestD = d; best = b; }
            }
            juce::StringArray lines;
            lines.add (Theme::formatHz (f) + "   " + noteName (f));
            for (int s : a.streams)
            {
                const auto& res = analyser.result (s);
                if (best < res.spectrumDb.size() && best < res.specAvg.size())
                    lines.add (juce::String (s == 0 ? "A " : "B ") + formatValue (valueFor (res, best)));
            }
            const float w = page == Page::Correlation ? 160.0f : 128.0f, h = 16.0f * lines.size() + 6;
            auto box = juce::Rectangle<float> (hover.x + 10, r.getY() + 8, w, h);
            if (box.getRight() > r.getRight()) box.setX (hover.x - 10 - w);
            g.setColour (Theme::panel.withAlpha (0.92f));
            g.fillRoundedRectangle (box, 4);
            g.setFont (Theme::font (12.0f));
            for (int i = 0; i < lines.size(); ++i)
            {
                g.setColour (i == 0 ? Theme::text : (lines[i].startsWith ("A") ? Theme::streamA : Theme::streamB));
                g.drawText (lines[i], box.reduced (6, 3).withHeight (16).translated (0, 16.0f * i), juce::Justification::centredLeft);
            }
        }
    }

    void paintLoudness (juce::Graphics& g)
    {
        auto r = getLocalBounds().reduced (14);
        auto cols = r.removeFromTop (juce::jmin (236, r.getHeight() / 2 + 20));
        const float ga = proc.getMatchGainA(), gb = currentTrackMatch();
        auto column = [&] (juce::Rectangle<int> c, const refdeck::LoudnessMeter& m, float gain, int s, const juce::String& title)
        {
            const auto col = colourFor (s);
            g.setColour (Theme::bg); g.fillRoundedRectangle (c.toFloat(), 6);
            c = c.reduced (12, 8);
            g.setColour (col); g.setFont (Theme::font (15.0f, true));
            g.drawText (title, c.removeFromTop (22), juce::Justification::left);
            const float I = m.getIntegrated();
            auto add = [gain] (float v) { return v > -99 ? v + gain : -100.0f; };
            const float tpMax = add (m.truePeakMax.load());
            const float lra = m.getLoudnessRange();
            struct Row { const char* name; juce::String value; const char* unit; };
            const Row rows[] = {
                { "Integrated",  Theme::formatLufs (add (I)), "LUFS" },
                { "Short-term",  Theme::formatLufs (add (m.shortTerm.load())), "LUFS" },
                { "Momentary",   Theme::formatLufs (add (m.momentary.load())), "LUFS" },
                { "True peak max", Theme::formatDb (tpMax), "dBTP" },
                { "RMS (300 ms)", Theme::formatDb (add (m.rms.load())), "dBFS" },
                { "PLR (dynamic range)", (I > -99 && tpMax > -99) ? juce::String (std::max (0.0f, tpMax - add (I)), 1) : juce::String ("--"), "LU" },
                { "PSR (short-term)", (m.shortTerm.load() > -99) ? juce::String (std::max (0.0f, m.shortTermPeak.load() - m.shortTerm.load()), 1) : juce::String ("--"), "LU" },
                { "Loudness range (LRA)", lra >= 0 ? juce::String (lra, 1) : juce::String ("--"), "LU" },
                { "Measured", Theme::formatTime (m.getMeasuredSeconds()), "" },
            };
            const int rowH = juce::jmax (15, c.getHeight() / 9);
            const float tgt = proc.targetLufs.load();
            const float overVals[] = { add (I), add (m.shortTerm.load()), add (m.momentary.load()) };
            for (size_t k = 0; k < std::size (rows); ++k)
            {
                const auto& row = rows[k];
                auto line = c.removeFromTop (rowH);
                g.setColour (Theme::textDim); g.setFont (Theme::font (13.0f));
                g.drawText (row.name, line.removeFromLeft (line.getWidth() / 2), juce::Justification::left);
                // loudness above the target, or true peak above -1 dBTP, turns red
                const bool over = (k < 3 && overVals[k] > -99.0f && overVals[k] > tgt + 0.05f) || (k == 3 && tpMax > -1.0f);
                g.setColour (over ? Theme::warn : Theme::text);
                g.setFont (Theme::font (k == 0 ? 17.0f : 14.0f, true));
                g.drawText (row.value + " " + row.unit, line, juce::Justification::right);
            }
        };
        auto left = cols.removeFromLeft (cols.getWidth() / 2 - 6);
        cols.removeFromLeft (12);
        column (left, proc.meterA, ga, 0, "A  Mix" + juce::String (std::abs (ga) > 0.01f ? "  (match " + Theme::formatDb (ga) + " dB)" : ""));
        column (cols, proc.meterB, gb, 1, "B  Reference" + juce::String (std::abs (gb) > 0.01f ? "  (match " + Theme::formatDb (gb) + " dB)" : ""));

        // history: any of I / S / M, window 10 s - 10 min or everything (fit), optional auto-scale
        r.removeFromTop (12);
        auto hr = r.toFloat().reduced (30, 4).withTrimmedBottom (12).withTrimmedRight (-24);
        g.setColour (Theme::bg); g.fillRect (hr);
        const double rate = analyser.tickRate();
        std::vector<int> streams;
        if (showA) streams.push_back (0);
        if (showB) streams.push_back (1);
        int maxCount = 1;
        for (int s : streams) maxCount = std::max ({ maxCount, loudS[s].count });
        const int window = loudHistSeconds > 0 ? (int) (loudHistSeconds * rate) : std::max ((int) (10 * rate), maxCount);
        const float tgt = proc.targetLufs.load();
        float lo = -48.0f, hi = 0.0f;
        if (autoScale)
        {
            float mn = 1e9f, mx = -1e9f;
            auto scan = [&] (const TimeHist& h) { for (int i = 0; i < std::min (window, h.count); ++i) { const float v = h.at (i); if (v > kGap + 1.0f) { mn = std::min (mn, v); mx = std::max (mx, v); } } };
            for (int s : streams) { if (histI) scan (loudI[s]); if (histS) scan (loudS[s]); if (histM) scan (loudM[s]); }
            if (mx > mn) { lo = std::floor (std::min (mn, tgt) - 2.0f); hi = std::ceil (std::max (mx, tgt) + 2.0f); }
        }
        auto yOf = [&] (float v) { return juce::jmap (juce::jlimit (lo, hi, v), lo, hi, hr.getBottom(), hr.getY()); };
        g.setFont (Theme::font (11.0f));
        const float step = hi - lo > 24 ? 6.0f : hi - lo > 10 ? 3.0f : 1.0f;
        for (float v = std::ceil (lo / step) * step; v <= hi + 1e-3f; v += step)
        {
            g.setColour (Theme::grid); g.drawHorizontalLine ((int) yOf (v), hr.getX(), hr.getRight());
            g.setColour (Theme::textDim); g.drawText (juce::String ((int) v), juce::Rectangle<float> (hr.getX() - 30, yOf (v) - 7, 26, 14), juce::Justification::centredRight);
        }
        paintTimeAxis (g, hr, window / rate);
        g.setColour (Theme::warn.withAlpha (0.07f));
        g.fillRect (hr.withBottom (yOf (tgt)));
        g.setColour (Theme::cue.withAlpha (0.7f));
        g.drawHorizontalLine ((int) yOf (tgt), hr.getX(), hr.getRight());
        for (int s : streams)
        {
            const auto col = colourFor (s);
            const float w = isMonitored (s) ? 1.8f : 1.3f;
            if (histM) drawHistory (g, hr, loudM[s], window, col.withAlpha (0.45f), yOf, 1.0f);
            if (histS) drawHistory (g, hr, loudS[s], window, col, yOf, w);
            if (histI) drawHistory (g, hr, loudI[s], window, col.brighter (0.5f), yOf, w + 0.8f);
        }
        juce::StringArray kinds;
        if (histI) kinds.add ("integrated (thick)");
        if (histS) kinds.add ("short-term");
        if (histM) kinds.add ("momentary (faint)");
        g.setColour (Theme::textDim); g.setFont (Theme::font (12.0f));
        g.drawText ("Loudness: " + kinds.joinIntoString (", ") + ". Yellow = target " + juce::String (juce::roundToInt (tgt)) + " LUFS; above it is shaded red",
                    hr.reduced (6, 2), juce::Justification::topLeft);
    }

    RefDeckProcessor& proc;
    Analyser& analyser;
    juce::Point<float> hover { -1, -1 };
    bool dragging = false;
};
