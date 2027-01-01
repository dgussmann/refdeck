#pragma once
#include <JuceHeader.h>
#include "../PluginProcessor.h"
#include "../Dsp/DocExport.h"
#include "../Dsp/Compare.h"
#include "../Dsp/ClaudeBrief.h"
#include "../Dsp/GuideReport.h"
#include "Theme.h"

// Draws a report Document (headings, paragraphs, bullets, tables) in the dark theme.
class ReportCanvas : public juce::Component
{
public:
    std::shared_ptr<refdeck::Document> doc;
    float scale = 1.0f;

    int measure (int width) { return (int) std::ceil (render (nullptr, (float) width)) + 24; }
    void paint (juce::Graphics& g) override { g.fillAll (Theme::panel); render (&g, (float) getWidth()); }

private:
    static juce::String str (const std::string& s) { return juce::String::fromUTF8 (s.c_str()); }

    float text (juce::Graphics* g, const juce::String& t, const juce::Font& f, juce::Colour c, float x, float y, float w)
    {
        juce::AttributedString as;
        as.append (t, f, c);
        // a word wider than the box (a long track name like "76-KIS1_140_D_Bass_Orbital_02") would run into the next column:
        // wrap such text by character instead
        bool tooLong = false;
        for (auto& word : juce::StringArray::fromTokens (t, " \n", ""))
            if (juce::GlyphArrangement::getStringWidth (f, word) > std::max (10.0f, w)) { tooLong = true; break; }
        as.setWordWrap (tooLong ? juce::AttributedString::byChar : juce::AttributedString::byWord);
        juce::TextLayout tl;
        tl.createLayout (as, std::max (10.0f, w));
        if (g != nullptr) tl.draw (*g, { x, y, w, tl.getHeight() });
        return tl.getHeight();
    }

    float render (juce::Graphics* g, float width)
    {
        const float s = scale, m = 18.0f * s, w = width - 2 * m;
        float y = m;
        if (doc == nullptr) return y;
        for (const auto& b : doc->blocks)
        {
            using B = refdeck::DocBlock;
            switch (b.type)
            {
                case B::Title:      y += text (g, str (b.text), Theme::font (22 * s, true), Theme::text, m, y, w) + 4 * s; break;
                case B::Heading:
                    y += 14 * s;
                    y += text (g, str (b.text), Theme::font (17 * s, true), Theme::text, m, y, w) + 3 * s;
                    if (g) { g->setColour (Theme::grid); g->fillRect (m, y, w, 1.0f); }
                    y += 7 * s; break;
                case B::SubHeading: y += 8 * s; y += text (g, str (b.text), Theme::font (14.5f * s, true), Theme::text, m, y, w) + 4 * s; break;
                case B::Paragraph:  y += text (g, str (b.text), Theme::font (13.5f * s), Theme::text, m, y, w) + 7 * s; break;
                case B::Small:      y += text (g, str (b.text), Theme::font (12.0f * s), Theme::textDim, m, y, w) + 7 * s; break;
                case B::Bullet:
                    if (g) { g->setColour (Theme::textDim); g->fillEllipse (m + 4 * s, y + 6 * s, 4.5f * s, 4.5f * s); }
                    y += text (g, str (b.text), Theme::font (13.5f * s), Theme::text, m + 16 * s, y, w - 16 * s) + 4 * s; break;
                case B::Table:
                {
                    const size_t nc = b.header.size();
                    float total = 0; for (size_t c = 0; c < nc; ++c) total += c < b.colWeights.size() ? b.colWeights[c] : 1.0f;
                    std::vector<float> cw (nc);
                    for (size_t c = 0; c < nc; ++c) cw[c] = w * (c < b.colWeights.size() ? b.colWeights[c] : 1.0f) / total;
                    const float pad = 5 * s, fs = (nc >= 7 ? 12.0f : 12.5f) * s;
                    auto row = [&] (const std::vector<std::string>& cells, int style)
                    {
                        const bool bold = style == 1 || style == -1;
                        const auto f = Theme::font (fs, bold);
                        float h = 0;
                        for (size_t c = 0; c < nc; ++c) h = std::max (h, text (nullptr, str (c < cells.size() ? cells[c] : ""), f, Theme::text, 0, 0, cw[c] - 2 * pad));
                        h += 2 * pad;
                        if (g)
                        {
                            const juce::Colour bg = style == -1 ? Theme::panelHi.brighter (0.15f) : style == 3 ? Theme::streamB.withAlpha (0.16f)
                                                  : style == 2 ? Theme::panelHi.withAlpha (0.6f) : style == 1 ? Theme::streamA.withAlpha (0.12f) : Theme::panelHi.withAlpha (0.25f);
                            float x = m;
                            for (size_t c = 0; c < nc; ++c)
                            {
                                g->setColour (bg); g->fillRect (x, y, cw[c], h);
                                g->setColour (Theme::grid); g->drawRect (x, y, cw[c], h, 1.0f);
                                text (g, str (c < cells.size() ? cells[c] : ""), f, style == 2 ? Theme::textDim : Theme::text, x + pad, y + pad, cw[c] - 2 * pad);
                                x += cw[c];
                            }
                        }
                        y += h;
                    };
                    y += 4 * s;
                    row (b.header, -1);
                    for (size_t r = 0; r < b.rows.size(); ++r) row (b.rows[r], r < b.rowStyle.size() ? b.rowStyle[r] : 0);
                    y += 10 * s;
                    break;
                }
            }
        }
        return y;
    }
};


// Reference comparison: pick which references go in group A and group B (one track or several each).
class CompareChooser : public juce::Component
{
public:
    std::function<void()> onCreate, onBack;

    explicit CompareChooser (RefDeckProcessor& p) : proc (p)
    {
        for (auto* b : { &createBtn, &backBtn, &selABtn, &othersBBtn, &clearBtn }) addAndMakeVisible (b);
        for (auto* e : { &nameA, &nameB }) { addAndMakeVisible (e); e->setJustification (juce::Justification::centredLeft); }
        addAndMakeVisible (listView);
        listView.setViewedComponent (&rows, false);
        listView.setScrollBarsShown (true, false);
        createBtn.setColour (juce::TextButton::buttonColourId, Theme::loop.withAlpha (0.45f));
        nameA.setText (proc.reportEngine.compareNameA, false);
        nameB.setText (proc.reportEngine.compareNameB, false);
        nameA.onTextChange = [this] { proc.reportEngine.compareNameA = nameA.getText(); };
        nameB.onTextChange = [this] { proc.reportEngine.compareNameB = nameB.getText(); };
        createBtn.setTooltip ("Describe how group B differs from group A");
        selABtn.setTooltip ("Put the reference selected in the track list into group A");
        othersBBtn.setTooltip ("Put every reference that isn't in group A into group B");
        createBtn.onClick = [this] { if (onCreate) onCreate(); };
        backBtn.onClick = [this] { if (onBack) onBack(); };
        clearBtn.onClick = [this] { proc.reportEngine.compareGroups.clear(); syncToggles(); };
        selABtn.onClick = [this]
        {
            if (auto t = proc.getTrack (proc.getSelectedIndex())) { proc.reportEngine.compareGroups[t->id] = 1; syncToggles(); }
        };
        othersBBtn.onClick = [this]
        {
            for (auto& rw : rows.items) if (group (rw->id) != 1) proc.reportEngine.compareGroups[rw->id] = 2;
            syncToggles();
        };
        refresh();
    }

    // the chosen groups, analysed tracks only
    std::set<int> ids (int g) const
    {
        std::set<int> out;
        for (auto& [id, grp] : proc.reportEngine.compareGroups) if (grp == g) out.insert (id);
        return out;
    }
    juce::String groupName (int g) const
    {
        auto t = (g == 1 ? nameA : nameB).getText().trim();
        return t.isEmpty() ? (g == 1 ? "Group A" : "Group B") : t;
    }

    // called from the Report page's timer: rebuild when the track list changes, update "analysing" marks
    void refresh()
    {
        auto tracks = proc.getTracksSnapshot();
        std::vector<int> idsNow; for (auto& t : tracks) idsNow.push_back (t->id);
        if (idsNow != shownIds)
        {
            shownIds = idsNow;
            rows.items.clear();
            for (auto& t : tracks)
            {
                auto rw = std::make_unique<Row>();
                rw->id = t->id;
                rw->name.setText (t->name, juce::dontSendNotification);
                rw->name.setColour (juce::Label::textColourId, Theme::text);
                rw->a.setClickingTogglesState (true); rw->b.setClickingTogglesState (true);
                rw->a.setColour (juce::TextButton::buttonOnColourId, Theme::streamA.withAlpha (0.7f));
                rw->b.setColour (juce::TextButton::buttonOnColourId, Theme::streamB.withAlpha (0.7f));
                const int id = t->id;
                rw->a.onClick = [this, id] { setGroup (id, 1); };
                rw->b.onClick = [this, id] { setGroup (id, 2); };
                for (juce::Component* c : { (juce::Component*) &rw->name, (juce::Component*) &rw->a, (juce::Component*) &rw->b }) rows.addAndMakeVisible (c);
                rows.items.push_back (std::move (rw));
            }
            // forget tracks that were removed
            for (auto it = proc.reportEngine.compareGroups.begin(); it != proc.reportEngine.compareGroups.end();)
                it = std::find (idsNow.begin(), idsNow.end(), it->first) == idsNow.end() ? proc.reportEngine.compareGroups.erase (it) : std::next (it);
            syncToggles();
            resized();
        }
        int nA = 0, nB = 0;
        for (auto& rw : rows.items)
        {
            const bool ready = proc.reportEngine.hasProfile (rw->id);
            const auto c = ready ? Theme::text : Theme::textDim;
            if (rw->name.findColour (juce::Label::textColourId) != c) rw->name.setColour (juce::Label::textColourId, c);
            if (ready && group (rw->id) == 1) ++nA;
            if (ready && group (rw->id) == 2) ++nB;
        }
        createBtn.setEnabled (nA > 0 && nB > 0);
        juce::String st = rows.items.empty() ? "No references loaded. Add some with + Files or + Folder."
                        : "Group A: " + juce::String (nA) + ", group B: " + juce::String (nB) + " analysed track" + (nA + nB == 1 ? "" : "s") + ".";
        if (st != status) { status = st; repaint(); }
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (Theme::panel);
        auto r = getLocalBounds().reduced (10, 8);
        g.setColour (Theme::text); g.setFont (Theme::font (16.0f, true));
        g.drawText ("Compare references", r.removeFromTop (22), juce::Justification::centredLeft);
        g.setColour (Theme::textDim); g.setFont (Theme::font (13.0f));
        g.drawFittedText ("Put one or more references in group A and one or more in group B, then press Create comparison. The report describes how B differs from A. "
                          "Name the groups if you like (for example \"Label releases\" and \"My last EP\"). Greyed tracks are still being analysed.",
                          r.removeFromTop (36), juce::Justification::topLeft, 2);
        g.setColour (Theme::text);
        g.drawText ("Name of group A", labelA, juce::Justification::centredLeft);
        g.drawText ("Name of group B", labelB, juce::Justification::centredLeft);
        g.setColour (Theme::textDim);
        g.drawText (status, statusArea, juce::Justification::centredLeft);
        g.drawText ("A", headA, juce::Justification::centred);
        g.drawText ("B", headB, juce::Justification::centred);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (10, 8);
        r.removeFromTop (22 + 36 + 4);
        auto n1 = r.removeFromTop (24); labelA = n1.removeFromLeft (120); nameA.setBounds (n1.removeFromLeft (260));
        r.removeFromTop (4);
        auto n2 = r.removeFromTop (24); labelB = n2.removeFromLeft (120); nameB.setBounds (n2.removeFromLeft (260));
        r.removeFromTop (8);
        auto bt = r.removeFromTop (26);
        createBtn.setBounds (bt.removeFromLeft (160)); bt.removeFromLeft (6);
        backBtn.setBounds (bt.removeFromLeft (130)); bt.removeFromLeft (18);
        selABtn.setBounds (bt.removeFromLeft (150)); bt.removeFromLeft (6);
        othersBBtn.setBounds (bt.removeFromLeft (150)); bt.removeFromLeft (6);
        clearBtn.setBounds (bt.removeFromLeft (80));
        r.removeFromTop (6);
        statusArea = r.removeFromTop (18);
        auto head = r.removeFromTop (18);
        headA = head.removeFromLeft (40); headB = head.removeFromLeft (40);
        listView.setBounds (r);
        const int w = r.getWidth() - listView.getScrollBarThickness();
        const int rh = 26;
        rows.setSize (w, juce::jmax (r.getHeight(), (int) rows.items.size() * rh));
        int y = 0;
        for (auto& rw : rows.items)
        {
            juce::Rectangle<int> line (0, y, w, rh - 2);
            rw->a.setBounds (line.removeFromLeft (36).reduced (2, 1)); line.removeFromLeft (4);
            rw->b.setBounds (line.removeFromLeft (36).reduced (2, 1)); line.removeFromLeft (8);
            rw->name.setBounds (line);
            y += rh;
        }
    }

private:
    struct Row { int id = 0; juce::Label name; juce::TextButton a { "A" }, b { "B" }; };
    struct Rows : juce::Component { std::vector<std::unique_ptr<Row>> items; };

    int group (int id) const { auto it = proc.reportEngine.compareGroups.find (id); return it == proc.reportEngine.compareGroups.end() ? 0 : it->second; }
    void setGroup (int id, int g)
    {
        auto& m = proc.reportEngine.compareGroups;
        if (group (id) == g) m.erase (id); else m[id] = g;   // clicking the lit button takes the track out again
        syncToggles();
    }
    void syncToggles()
    {
        for (auto& rw : rows.items)
        {
            rw->a.setToggleState (group (rw->id) == 1, juce::dontSendNotification);
            rw->b.setToggleState (group (rw->id) == 2, juce::dontSendNotification);
        }
        refreshStatusOnly();
    }
    void refreshStatusOnly() { status.clear(); }

    RefDeckProcessor& proc;
    juce::TextButton createBtn { "Create comparison" }, backBtn { "Back to report" }, selABtn { "Selected track -> A" }, othersBBtn { "All others -> B" }, clearBtn { "Clear" };
    juce::TextEditor nameA, nameB;
    juce::Viewport listView;
    Rows rows;
    std::vector<int> shownIds;
    juce::String status;
    juce::Rectangle<int> labelA, labelB, statusArea, headA, headB;
};

// The Report page: analysis status, Create report, the report itself, and Save as PDF / Word.
class ReportView : public juce::Component
{
public:
    std::function<float()> getPsrTarget;    // the Dynamics page's PSR target

    explicit ReportView (RefDeckProcessor& p) : proc (p)
    {
        for (auto* b : { &createBtn, &pauseBtn, &resetBtn, &pdfBtn, &wordBtn, &revealBtn, &compareBtn, &claudeBtn }) addAndMakeVisible (b);
        addChildComponent (chooserPanel);
        chooserPanel.onBack = [this] { showChooser (false); };
        chooserPanel.onCreate = [this] { createComparison(); };
        compareBtn.onClick = [this] { showChooser (! chooserPanel.isVisible()); };
        claudeBtn.onClick = [this] { copyForClaude(); };
        claudeBtn.setColour (juce::TextButton::buttonColourId, juce::Colour (0xffd97757).withAlpha (0.55f));
        claudeBtn.setTooltip ("Copy the full analysis - the report plus per-track numbers from the Lanes page, a section-by-section timeline "
                              "and your Live track list - as text to paste into a Claude chat for AI recommendations");
        compareBtn.setTooltip ("Compare reference tracks with each other - one track or a group against another - and write a report on how they differ");
        addAndMakeVisible (scopeBox);
        addAndMakeVisible (typeBox);
        typeBox.addItemList ({ "RefDeck report", "Mix guide report" }, 1);
        typeBox.setSelectedItemIndex (0, juce::dontSendNotification);
        typeBox.setTooltip ("RefDeck report: RefDeck's own findings and recommendations. Mix guide report: walks your mix through the Mixing & Mastering "
                            "Cheat Sheet Binder's workflow (foundation, problems, width, arc, limiter stress test, final checks) and measures each step");
        typeBox.onChange = [this] { if (proc.reportEngine.lastReport != nullptr && ! lastWasComparison) createReport(); };
        addAndMakeVisible (viewport);
        viewport.setViewedComponent (&canvas, false);
        viewport.setScrollBarsShown (true, false);
        pauseBtn.setClickingTogglesState (true);
        pauseBtn.setColour (juce::TextButton::buttonOnColourId, Theme::warn.withAlpha (0.55f));
        scopeBox.addItemList ({ "Compare with all references", "Compare with the selected reference" }, 1);
        scopeBox.setSelectedItemIndex (0, juce::dontSendNotification);
        createBtn.setColour (juce::TextButton::buttonColourId, Theme::loop.withAlpha (0.45f));

        createBtn.setTooltip ("Compare the analysed part of your mix with the references and write the report");
        pauseBtn.setTooltip ("Stop adding to the mix analysis (for example while you play other songs through the project)");
        resetBtn.setTooltip ("Throw away the mix analysis, the Phasing page's results and the recorded Lanes (they all feed the report and the brief) and start again - do this after changing the mix");
        pdfBtn.setTooltip ("Save the report as a PDF file");
        wordBtn.setTooltip ("Save the report as a Word document (.docx)");
        revealBtn.setTooltip ("Show the saved file in the Finder");

        createBtn.onClick = [this] { createReport(); };
        pauseBtn.onClick  = [this] { proc.reportEngine.captureEnabled.store (! pauseBtn.getToggleState()); tick(); };
        // the phasing findings join the report, so a fresh report starts them afresh too
        resetBtn.onClick  = [this] { proc.reportEngine.resetMix(); proc.phaseEngine.reset(); proc.startNewLanesHistory(); message = "Mix analysis, phasing and lanes cleared. Play the song from the start to measure it again."; tick(); };
        pdfBtn.onClick    = [this] { save (false); };
        wordBtn.onClick   = [this] { save (true); };
        revealBtn.onClick = [this] { if (lastSaved.existsAsFile()) lastSaved.revealToUser(); };
        revealBtn.setVisible (false);

        canvas.doc = proc.reportEngine.lastReport;
        pauseBtn.setToggleState (! proc.reportEngine.captureEnabled.load(), juce::dontSendNotification);
        if (canvas.doc == nullptr) canvas.doc = std::make_shared<refdeck::Document> (instructions());
        tick();
    }

    void setScale (float s) { canvas.scale = s; resized(); }

    // ~30 Hz from the editor while the page is showing
    void tick()
    {
        auto& e = proc.reportEngine;
        const double secs = e.mixSeconds();
        const auto rs = e.referenceStatus();
        const int selected = proc.getSelectedIndex();
        auto selTrack = proc.getTrack (selected);
        const bool selOnly = scopeBox.getSelectedItemIndex() == 1;
        const int usable = selOnly ? (selTrack != nullptr && e.hasProfile (selTrack->id) ? 1 : 0) : rs.ready;

        juce::String mixLine = "Your mix: " + Theme::formatTime (secs).upToFirstOccurrenceOf (".", false, false) + " analysed";
        if (! e.captureEnabled.load()) mixLine += "  (paused)";
        else if (proc.isHostPlaying()) mixLine += "  (recording while the song plays)";
        else mixLine += secs < kMinSeconds ? "  - press play in your DAW" : "";
        if (secs < kMinSeconds) mixLine += ". Needs at least 1:00; the whole song gives the best result.";
        else if (secs < kGoodSeconds) mixLine += ". Enough for a report; playing the whole song makes it more reliable.";

        juce::String refLine;
        const int total = rs.ready + rs.pending;
        if (total == 0) refLine = "References: none loaded. Add at least one with + Files or + Folder (any number of tracks).";
        else
        {
            refLine = "References: " + juce::String (rs.ready) + " of " + juce::String (total) + " analysed";
            if (rs.analysing.isNotEmpty()) refLine += " (now: " + rs.analysing + ")";
            if (selOnly) refLine += selTrack != nullptr ? ". Comparing with: " + selTrack->name : ". Select a reference in the list.";
        }
        const bool ready = secs >= kMinSeconds && usable > 0;
        if (ready != createBtn.isEnabled()) createBtn.setEnabled (ready);
        const bool hasReport = proc.reportEngine.lastReport != nullptr;
        pdfBtn.setEnabled (hasReport); wordBtn.setEnabled (hasReport);
        progress = juce::jlimit (0.0, 1.0, secs / kGoodSeconds);
        if (mixLine != statusMix || refLine != statusRefs) { statusMix = mixLine; statusRefs = refLine; repaint (0, 0, getWidth(), headerH); }
        if (chooserPanel.isVisible()) chooserPanel.refresh();
        if (e.capture.dropped.exchange (false)) message = "Some audio was skipped because the computer was busy; the analysis carries on.";
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (Theme::bg);
        auto r = getLocalBounds().removeFromTop (headerH).reduced (6, 4);
        r.removeFromTop (2 * (buttonsH + 6));
        g.setFont (Theme::font (13.0f));
        g.setColour (Theme::text);
        g.drawFittedText (statusMix, r.removeFromTop (18), juce::Justification::centredLeft, 1);
        auto bar = r.removeFromTop (6).withWidth (juce::jmin (r.getWidth(), 360)).toFloat();
        g.setColour (Theme::panelHi); g.fillRoundedRectangle (bar, 3.0f);
        const float minX = (float) (kMinSeconds / kGoodSeconds);
        g.setColour (progress >= minX ? Theme::loop : Theme::cue);
        g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * (float) progress), 3.0f);
        g.setColour (Theme::textDim); g.fillRect (bar.getX() + bar.getWidth() * minX, bar.getY() - 2, 1.0f, bar.getHeight() + 4);
        r.removeFromTop (4);
        g.setColour (Theme::text);
        g.drawFittedText (statusRefs, r.removeFromTop (18), juce::Justification::centredLeft, 1);
        g.setColour (Theme::textDim);
        g.drawFittedText (message, r.removeFromTop (18), juce::Justification::centredLeft, 1);
    }

    void resized() override
    {
        auto r = getLocalBounds();
        auto head = r.removeFromTop (headerH).reduced (6, 4);
        auto row = head.removeFromTop (buttonsH);
        createBtn.setBounds (row.removeFromLeft (130)); row.removeFromLeft (6);
        typeBox.setBounds (row.removeFromLeft (170)); row.removeFromLeft (6);
        scopeBox.setBounds (row.removeFromLeft (250)); row.removeFromLeft (12);
        pauseBtn.setBounds (row.removeFromLeft (120)); row.removeFromLeft (6);
        resetBtn.setBounds (row.removeFromLeft (120));
        // save buttons get their own row so they never get squeezed out on narrow windows
        head.removeFromTop (6);
        auto row2 = head.removeFromTop (buttonsH);
        pdfBtn.setBounds (row2.removeFromLeft (130)); row2.removeFromLeft (6);
        wordBtn.setBounds (row2.removeFromLeft (130)); row2.removeFromLeft (6);
        revealBtn.setBounds (row2.removeFromLeft (130)); row2.removeFromLeft (18);
        compareBtn.setBounds (row2.removeFromLeft (170)); row2.removeFromLeft (6);
        claudeBtn.setBounds (row2.removeFromLeft (140));
        viewport.setBounds (r);
        chooserPanel.setBounds (r);
        const int w = r.getWidth() - viewport.getScrollBarThickness();
        canvas.setSize (w, juce::jmax (r.getHeight(), canvas.measure (w)));
    }

private:
    static constexpr double kMinSeconds = 60.0, kGoodSeconds = 180.0;
    static constexpr int headerH = 136, buttonsH = 26;

    static refdeck::Document instructions()
    {
        refdeck::Document d;
        d.title1 ("Mix report");
        d.para ("RefDeck compares your mix with your reference tracks on every measure it has - loudness, true peak, density (PSR and PLR), "
                "contrast between sections, tonal balance, stereo width, phase and left/right balance - and tells you what to change to get closer to them.");
        d.h2 ("How to make one");
        d.bullet ("Load at least one reference track (+ Files or + Folder). You can use as many as you like; RefDeck analyses each whole file in the background.");
        d.bullet ("Play your mix in your DAW. RefDeck measures it while the song plays, whichever page is showing. Play at least a minute - the whole song is best, so the drops and the quieter parts are both included.");
        d.bullet ("For a clean read, turn the DAW's loop off, play once from the start and stop at the end of the song - looped bars would count twice.");
        d.bullet ("Press Create report. Save it as a PDF or a Word document wherever you like.");
        d.bullet ("After changing the mix, press Reset analysis and play the song again before making a new report.");
        d.bullet ("To compare reference tracks with each other, press Compare references..., put one or more tracks in group A and in group B, and press Create comparison. No playback is needed.");
        d.small ("The mix is measured before any match gain, so Match and the A/B levels don't change the results. Pause analysis stops it measuring, for example while you play something else through the project.");
        return d;
    }

    void createReport()
    {
        auto& e = proc.reportEngine;
        int onlyId = -1;
        if (scopeBox.getSelectedItemIndex() == 1)
            if (auto t = proc.getTrack (proc.getSelectedIndex())) onlyId = t->id;
        auto refs = e.referenceProfiles (onlyId);
        if (refs.empty()) { message = "No analysed reference yet - wait for the references to finish analysing."; repaint(); return; }
        const auto mix = e.mixProfile();
        if (! mix.valid()) { message = "The mix analysis is empty - play the song in your DAW."; repaint(); return; }

        refdeck::ReportOptions o;
        o.psrTarget = getPsrTarget ? getPsrTarget() : 8.0f;
        o.dateText = juce::Time::getCurrentTime().formatted ("%d %B %Y, %H:%M").toStdString();
        o.bpm = proc.getHostBpm(); o.timeSigNum = proc.getTimeSigNum(); o.timeSigDen = proc.getTimeSigDen();
        if (proc.phaseEngine.sends().size() >= 2) o.extra = proc.phaseEngine.findings();   // track phasing joins the summary
        {
            // who owns the hits that reach the top of the main output? Only drums that do are worth clipping
            const auto pk = proc.laneStore.breakdown (0.0, proc.laneStore.extentSec(), 1, refdeck::LaneBreakdownMode::Peaks, refdeck::LaneLevel::Tracks);
            std::map<std::string, float> share;
            for (size_t k = 0; k < pk.names.size(); ++k) share[pk.names[k]] = pk.total[k];
            const bool known = pk.framesUsed >= 20;
            if (known)
            {
                std::vector<std::pair<std::string, float>> v (share.begin(), share.end());
                std::sort (v.begin(), v.end(), [] (auto& a, auto& b) { return a.second > b.second; });
                for (auto& x : v) if (x.second >= 0.05f && x.first.find (" [pre]") == std::string::npos) o.peakOwners.push_back (x);
            }
            for (auto& i : proc.laneStore.list())                                            // are the drums already clipped?
                if (! i.isMain && ! i.isRef && ! i.isGroup && ! i.muted && ! i.stale && refdeck::isKickOrSnareName (i.name) && i.name.find (" [pre]") == std::string::npos)
                {
                    if (known && share[i.name] < 0.03f) continue;                            // never reaches the top: nothing to gain
                    if (const float c = proc.laneStore.hitCrest (i.name); c > 0) o.drumHitCrest.push_back ({ i.name, c });
                }
        }
        o.sendsConnected = (int) proc.phaseEngine.sends().size();
        o.lanesPaused = proc.phaseEngine.lanesPaused.load();
        const bool guide = typeBox.getSelectedItemIndex() == 1;
        auto doc = std::make_shared<refdeck::Document> (guide ? refdeck::buildGuideReport (mix, refs, o, &proc.laneStore) : refdeck::buildReport (mix, refs, o));
        // track-against-track phasing, when RefDeck Sends are measuring: insert it before "About these measurements"
        if (! guide && proc.phaseEngine.sends().size() >= 2)
            if (auto ph = proc.phaseEngine.document())
            {
                std::vector<refdeck::DocBlock> add;
                refdeck::DocBlock h; h.type = refdeck::DocBlock::Heading; h.text = "Track phasing (between tracks)"; add.push_back (h);
                for (auto b : ph->blocks)
                {
                    if (b.type == refdeck::DocBlock::Title) continue;
                    if (b.type == refdeck::DocBlock::Heading) b.type = refdeck::DocBlock::SubHeading;
                    add.push_back (b);
                }
                auto& bl = doc->blocks;
                auto at = std::find_if (bl.begin(), bl.end(), [] (const refdeck::DocBlock& x) { return x.type == refdeck::DocBlock::Heading && x.text == "About these measurements"; });
                bl.insert (at, add.begin(), add.end());
            }
        e.lastReport = doc;
        lastWasComparison = false;
        canvas.doc = doc;
        message = juce::String (guide ? "Mix guide report" : "Report") + " created from " + Theme::formatTime (mix.seconds).upToFirstOccurrenceOf (".", false, false) + " of your mix and "
                  + juce::String ((int) refs.size()) + (refs.size() == 1 ? " reference." : " references.");
        resized();
        viewport.setViewPosition (0, 0);
        tick();
        repaint();
    }

    // Everything RefDeck knows about the mix, as Markdown on the clipboard, ready to paste into a Claude chat
    void copyForClaude()
    {
        if (proc.reportEngine.lastReport == nullptr || lastWasComparison) createReport();   // the brief always carries a mix report
        auto doc = proc.reportEngine.lastReport;
        if (doc == nullptr || lastWasComparison) return;                                   // createReport() has said why
        auto& e = proc.reportEngine;
        int onlyId = -1;
        if (scopeBox.getSelectedItemIndex() == 1)
            if (auto t = proc.getTrack (proc.getSelectedIndex())) onlyId = t->id;
        refdeck::BriefOptions o;
        o.dateText = juce::Time::getCurrentTime().formatted ("%d %B %Y, %H:%M").toStdString();
        o.bpm = proc.getHostBpm(); o.timeSigNum = proc.getTimeSigNum(); o.timeSigDen = proc.getTimeSigDen();
        o.psrTarget = getPsrTarget ? getPsrTarget() : 8.0f;
        o.mixSeconds = e.mixProfile().seconds;
        o.sendsConnected = (int) proc.phaseEngine.sends().size();
        o.lanesPaused = proc.phaseEngine.lanesPaused.load();
        for (auto& r : e.referenceProfiles (onlyId)) o.referenceNames.push_back (r.name);
        if (auto* arr = proc.phaseEngine.setupStatus().getProperty ("tracks", {}).getArray())
            for (auto& t : *arr)
            {
                refdeck::BriefTrack bt;
                bt.name = t.getProperty ("name", "").toString().toStdString();
                bt.group = t.getProperty ("group", "").toString().toStdString();
                bt.isGroup = (bool) t.getProperty ("isGroup", false);
                bt.muted = (bool) t.getProperty ("muted", false);
                if (t.hasProperty ("volumeDb")) { bt.faderDb = (double) t.getProperty ("volumeDb", 0.0); bt.hasFader = true; }
                if (! bt.name.empty()) o.liveTracks.push_back (bt);
            }
        const auto text = refdeck::buildClaudeBrief (*doc, proc.laneStore, o);
        juce::SystemClipboard::copyTextToClipboard (juce::String::fromUTF8 (text.c_str()));
        message = "Copied for Claude (" + juce::String ((int) (text.size() / 1024) + 1) + " KB). Paste it into your Claude chat and ask for recommendations.";
        repaint();
    }

    void showChooser (bool show)
    {
        chooserPanel.setVisible (show);
        viewport.setVisible (! show);
        compareBtn.setButtonText (show ? "Back to report" : "Compare references...");
        if (show) chooserPanel.refresh();
    }

    void createComparison()
    {
        auto& e = proc.reportEngine;
        auto A = e.profilesFor (chooserPanel.ids (1)), B = e.profilesFor (chooserPanel.ids (2));
        if (A.empty() || B.empty()) { message = "Put at least one analysed reference in each group."; repaint(); return; }
        refdeck::CompareOptions o;
        o.nameA = chooserPanel.groupName (1).toStdString(); o.nameB = chooserPanel.groupName (2).toStdString();
        if (o.nameA == o.nameB) { o.nameA += " (A)"; o.nameB += " (B)"; }
        o.dateText = juce::Time::getCurrentTime().formatted ("%d %B %Y, %H:%M").toStdString();
        auto doc = std::make_shared<refdeck::Document> (refdeck::buildComparison (A, B, o));
        e.lastReport = doc;
        lastWasComparison = true;
        canvas.doc = doc;
        message = "Comparison created: " + juce::String (o.nameA) + " (" + juce::String ((int) A.size()) + ") against " + juce::String (o.nameB) + " (" + juce::String ((int) B.size()) + ").";
        showChooser (false);
        resized();
        viewport.setViewPosition (0, 0);
        tick();
        repaint();
    }

    void save (bool word)
    {
        auto doc = proc.reportEngine.lastReport;
        if (doc == nullptr) return;
        static juce::File lastFolder;
        auto folder = lastFolder.isDirectory() ? lastFolder : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
        const auto name = juce::String (lastWasComparison ? "RefDeck comparison " : "RefDeck report ") + juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H%M") + (word ? ".docx" : ".pdf");
        chooser = std::make_unique<juce::FileChooser> (word ? "Save the report as a Word document" : "Save the report as a PDF",
                                                       folder.getChildFile (name), word ? "*.docx" : "*.pdf");
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
            [this, doc, word] (const juce::FileChooser& fc)
            {
                auto f = fc.getResult();
                if (f == juce::File()) return;
                f = f.withFileExtension (word ? "docx" : "pdf");
                lastFolder = f.getParentDirectory();
                const bool ok = word ? writeDocx (*doc, f) : writePdf (*doc, f);
                if (ok) { lastSaved = f; message = "Saved: " + f.getFullPathName(); revealBtn.setVisible (true); }
                else message = "Couldn't save to " + f.getFullPathName() + " - check the folder is writable.";
                repaint();
            });
    }

    static bool writePdf (const refdeck::Document& doc, const juce::File& f)
    {
        const auto pdf = refdeck::documentToPdf (doc);
        juce::TemporaryFile tmp (f);
        if (! tmp.getFile().replaceWithData (pdf.data(), pdf.size())) return false;
        return tmp.overwriteTargetFileWithTemporary();
    }

    static bool writeDocx (const refdeck::Document& doc, const juce::File& f)
    {
        juce::ZipFile::Builder zip;
        for (auto& part : refdeck::documentToDocxParts (doc))
            zip.addEntry (std::make_unique<juce::MemoryInputStream> (part.second.data(), part.second.size(), true), 6, part.first, juce::Time::getCurrentTime());
        juce::TemporaryFile tmp (f);
        {
            juce::FileOutputStream out (tmp.getFile());
            if (! out.openedOk()) return false;
            if (! zip.writeToStream (out, nullptr)) return false;
            out.flush();
            if (out.getStatus().failed()) return false;
        }
        return tmp.overwriteTargetFileWithTemporary();
    }

    RefDeckProcessor& proc;
    juce::TextButton createBtn { "Create report" }, pauseBtn { "Pause analysis" }, resetBtn { "Reset analysis" };
    juce::TextButton pdfBtn { "Save PDF..." }, wordBtn { "Save Word..." }, revealBtn { "Show in Finder" };
    juce::TextButton compareBtn { "Compare references..." };
    juce::TextButton claudeBtn { "Copy for Claude" };
    CompareChooser chooserPanel { proc };
    bool lastWasComparison = false;
    juce::ComboBox scopeBox, typeBox;
    juce::Viewport viewport;
    ReportCanvas canvas;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::String statusMix, statusRefs, message;
    juce::File lastSaved;
    double progress = 0.0;
};
