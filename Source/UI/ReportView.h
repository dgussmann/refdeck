#pragma once
#include <JuceHeader.h>
#include "../PluginProcessor.h"
#include "../Dsp/DocExport.h"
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
        as.setWordWrap (juce::AttributedString::byWord);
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

// The Report page: analysis status, Create report, the report itself, and Save as PDF / Word.
class ReportView : public juce::Component
{
public:
    std::function<float()> getPsrTarget;    // the Dynamics page's PSR target

    explicit ReportView (RefDeckProcessor& p) : proc (p)
    {
        for (auto* b : { &createBtn, &pauseBtn, &resetBtn, &pdfBtn, &wordBtn, &revealBtn }) addAndMakeVisible (b);
        addAndMakeVisible (scopeBox);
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
        resetBtn.setTooltip ("Throw away the mix analysis and start again - do this after changing the mix");
        pdfBtn.setTooltip ("Save the report as a PDF file");
        wordBtn.setTooltip ("Save the report as a Word document (.docx)");
        revealBtn.setTooltip ("Show the saved file in the Finder");

        createBtn.onClick = [this] { createReport(); };
        pauseBtn.onClick  = [this] { proc.reportEngine.captureEnabled.store (! pauseBtn.getToggleState()); tick(); };
        resetBtn.onClick  = [this] { proc.reportEngine.resetMix(); message = "Mix analysis cleared. Play the song again to measure it."; tick(); };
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
        scopeBox.setBounds (row.removeFromLeft (250)); row.removeFromLeft (12);
        pauseBtn.setBounds (row.removeFromLeft (120)); row.removeFromLeft (6);
        resetBtn.setBounds (row.removeFromLeft (120));
        // save buttons get their own row so they never get squeezed out on narrow windows
        head.removeFromTop (6);
        auto row2 = head.removeFromTop (buttonsH);
        pdfBtn.setBounds (row2.removeFromLeft (130)); row2.removeFromLeft (6);
        wordBtn.setBounds (row2.removeFromLeft (130)); row2.removeFromLeft (6);
        revealBtn.setBounds (row2.removeFromLeft (130));
        viewport.setBounds (r);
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
        auto doc = std::make_shared<refdeck::Document> (refdeck::buildReport (mix, refs, o));
        // track-against-track phasing, when RefDeck Sends are measuring: insert it before "About these measurements"
        if (proc.phaseEngine.sends().size() >= 2)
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
        canvas.doc = doc;
        message = "Report created from " + Theme::formatTime (mix.seconds).upToFirstOccurrenceOf (".", false, false) + " of your mix and "
                  + juce::String ((int) refs.size()) + (refs.size() == 1 ? " reference." : " references.");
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
        const auto name = "RefDeck report " + juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H%M") + (word ? ".docx" : ".pdf");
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
    juce::ComboBox scopeBox;
    juce::Viewport viewport;
    ReportCanvas canvas;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::String statusMix, statusRefs, message;
    juce::File lastSaved;
    double progress = 0.0;
};
