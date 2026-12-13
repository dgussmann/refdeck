#pragma once
#include "Theme.h"
#include "../PluginProcessor.h"

// Reference playlist: click = select, double-click = select and listen (B), drag = reorder, x = remove.
class TrackRows : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit TrackRows (RefDeckProcessor& p) : proc (p)
    {
        setTooltip ("Gain box: drag up/down to trim a reference (Shift = fine), double-click to reset. Match sets it for you.");
    }

    static constexpr int rowH = 34;

    void refresh()
    {
        tracks = proc.getTracksSnapshot();
        setSize (getWidth(), juce::jmax (1, (int) tracks.size() * rowH));
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const int sel = proc.getSelectedIndex();
        for (int i = 0; i < (int) tracks.size(); ++i)
        {
            auto& t = *tracks[(size_t) i];
            auto r = juce::Rectangle<int> (0, i * rowH, getWidth(), rowH).reduced (2, 1);
            const bool isSel = i == sel;
            g.setColour (isSel ? Theme::streamB.withAlpha (proc.isMonitoringB() ? 0.30f : 0.16f) : (i == hoverRow ? Theme::panelHi : Theme::panel));
            g.fillRoundedRectangle (r.toFloat(), 4);
            if (isSel) { g.setColour (Theme::streamB); g.fillRect (r.removeFromLeft (3)); } else r.removeFromLeft (3);

            r.removeFromLeft (4);
            g.setColour (Theme::textDim); g.setFont (Theme::font (12.0f));
            g.drawText (juce::String (i + 1), r.removeFromLeft (20), juce::Justification::centredLeft);

            auto x = r.removeFromRight (20);
            if (i == hoverRow) { g.setColour (Theme::textDim); g.drawText (juce::CharPointer_UTF8 ("\xc3\x97"), x, juce::Justification::centred); }

            // per-track gain box (set by Match, or trimmed by hand)
            auto gb = r.removeFromRight (kGainW).reduced (2, 6).toFloat();
            r.removeFromRight (4);
            const float gdb = t.matchGainDb.load();
            g.setColour (Theme::bg.withAlpha (0.7f)); g.fillRoundedRectangle (gb, 3);
            g.setColour (std::abs (gdb) > 0.01f ? Theme::text : Theme::textDim);
            g.setFont (Theme::font (11.5f, std::abs (gdb) > 0.01f));
            g.drawText (Theme::formatDb (gdb), gb, juce::Justification::centred);

            auto top = r.removeFromTop (r.getHeight() / 2 + 2);
            g.setColour (isSel ? Theme::text : Theme::text.withAlpha (0.85f));
            g.setFont (Theme::font (13.5f, isSel));
            g.drawText (t.name, top, juce::Justification::bottomLeft, true);

            g.setFont (Theme::font (11.5f));
            juce::String info;
            const int st = t.state.load();
            if (st == RefTrack::Loading) { info = "loading + analysing..."; g.setColour (Theme::textDim); }
            else if (st == RefTrack::Failed) { info = t.file.existsAsFile() ? "could not read file" : "file missing"; g.setColour (Theme::warn); }
            else
            {
                info = Theme::formatLufs (t.lufs.load()) + " LUFS   " + Theme::formatDb (t.truePeak.load()) + " dBTP   " + Theme::formatTime (t.lengthSec.load());
                g.setColour (Theme::textDim);
            }
            g.drawText (info, r, juce::Justification::topLeft, true);
        }
        if (dragFrom >= 0 && dropAt >= 0)
        {
            g.setColour (Theme::streamB);
            g.fillRect (0, dropAt * rowH - 1, getWidth(), 2);
        }
        if (tracks.empty())
        {
            g.setColour (Theme::textDim); g.setFont (Theme::font (13.0f));
            g.drawFittedText ("Drop reference tracks or a folder here\n(WAV, AIFF, FLAC, MP3, M4A)", getLocalBounds().withHeight (80).reduced (10), juce::Justification::centred, 3);
        }
    }

    void mouseMove (const juce::MouseEvent& e) override { const int r = rowAt (e.y); if (r != hoverRow) { hoverRow = r; repaint(); } }
    void mouseExit (const juce::MouseEvent&) override { hoverRow = -1; repaint(); }

    bool inGainBox (int x) const { return x > getWidth() - 24 - kGainW - 4 && x <= getWidth() - 24; }

    void mouseDown (const juce::MouseEvent& e) override
    {
        const int r = rowAt (e.y);
        if (r < 0) return;
        if (e.mods.isPopupMenu()) { showRowMenu (r); return; }
        if (e.x > getWidth() - 24) { proc.removeTrack (r); refresh(); return; }
        if (inGainBox (e.x))
        {
            gainRow = r;
            gainStart = tracks[(size_t) r]->matchGainDb.load();
            return;
        }
        proc.selectTrack (r);
        dragFrom = r; dropAt = -1;
        repaint();
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        const int r = rowAt (e.y);
        if (r >= 0 && inGainBox (e.x)) { tracks[(size_t) r]->matchGainDb.store (0.0f); repaint(); return; }
        if (r >= 0 && e.x <= getWidth() - 24) { proc.selectTrack (r); proc.setMonitorB (true); }
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (gainRow >= 0 && gainRow < (int) tracks.size())
        {
            const float step = e.mods.isShiftDown() ? 0.02f : 0.1f;   // dB per pixel
            const float v = juce::jlimit (-24.0f, 24.0f, gainStart - (float) e.getDistanceFromDragStartY() * step);
            tracks[(size_t) gainRow]->matchGainDb.store (std::round (v * 10.0f) / 10.0f);
            repaint();
            return;
        }
        if (dragFrom < 0 || e.getDistanceFromDragStart() < 6) return;
        dropAt = juce::jlimit (0, (int) tracks.size(), (e.y + rowH / 2) / rowH);
        repaint();
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        if (gainRow >= 0) { gainRow = -1; return; }
        if (dragFrom >= 0 && dropAt >= 0)
        {
            int to = dropAt > dragFrom ? dropAt - 1 : dropAt;
            proc.moveTrack (dragFrom, to);
        }
        dragFrom = dropAt = -1;
        refresh();
    }

private:
    int rowAt (int y) const { const int r = y / rowH; return r >= 0 && r < (int) tracks.size() ? r : -1; }

    void showRowMenu (int r)
    {
        juce::PopupMenu m;
        m.addItem (1, "Listen to this reference (B)");
        m.addItem (3, "Show file in Finder");
        m.addItem (5, "Reset gain to 0 dB");
        m.addSeparator();
        m.addItem (4, "Remove");
        m.showMenuAsync (juce::PopupMenu::Options(), [this, r] (int res)
        {
            auto t = proc.getTrack (r);
            if (t == nullptr) return;
            if (res == 1) { proc.selectTrack (r); proc.setMonitorB (true); }
            if (res == 3) t->file.revealToUser();
            if (res == 4) proc.removeTrack (r);
            if (res == 5) t->matchGainDb.store (0.0f);
            refresh();
        });
    }

    RefDeckProcessor& proc;
    std::vector<RefTrackPtr> tracks;
    int hoverRow = -1, dragFrom = -1, dropAt = -1, gainRow = -1;
    float gainStart = 0.0f;
    static constexpr int kGainW = 48;
};

class TrackList : public juce::Component
{
public:
    explicit TrackList (RefDeckProcessor& p) : proc (p), rows (p)
    {
        addAndMakeVisible (viewport);
        viewport.setViewedComponent (&rows, false);
        viewport.setScrollBarsShown (true, false);
        for (auto* b : { &addFilesBtn, &addFolderBtn, &organiseBtn }) addAndMakeVisible (b);
        addFilesBtn.onClick = [this] { chooseFiles (false); };
        addFolderBtn.onClick = [this] { chooseFiles (true); };
        organiseBtn.onClick = [this] { organiseMenu(); };
    }

    void refresh() { rows.setSize (viewport.getMaximumVisibleWidth(), rows.getHeight()); rows.refresh(); }

    void paint (juce::Graphics& g) override
    {
        g.setColour (Theme::panel); g.fillRoundedRectangle (getLocalBounds().toFloat(), 6);
        g.setColour (Theme::textDim); g.setFont (Theme::font (12.0f, true));
        g.drawText ("REFERENCES", getLocalBounds().reduced (10, 6).removeFromTop (18), juce::Justification::left);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (6);
        r.removeFromTop (42); // title + match status (drawn by the editor)
        auto bottom = r.removeFromBottom (28);
        const int w = bottom.getWidth() / 3;
        addFilesBtn.setBounds (bottom.removeFromLeft (w).reduced (2, 0));
        addFolderBtn.setBounds (bottom.removeFromLeft (w).reduced (2, 0));
        organiseBtn.setBounds (bottom.reduced (2, 0));
        r.removeFromBottom (4);
        viewport.setBounds (r);
        rows.setSize (viewport.getMaximumVisibleWidth(), rows.getHeight());
        rows.refresh();
    }

private:
    void chooseFiles (bool folder)
    {
        const auto chooserFlags = folder ? (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories)
                                  : (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::canSelectMultipleItems);
        chooser = std::make_unique<juce::FileChooser> (folder ? "Import a folder of reference tracks" : "Add reference tracks",
                                                       lastDir, folder ? juce::String() : proc.getFormats().getWildcardForAllFormats());
        chooser->launchAsync (chooserFlags, [this] (const juce::FileChooser& fc)
        {
            auto res = fc.getResults();
            if (res.isEmpty()) return;
            lastDir = res[0].isDirectory() ? res[0] : res[0].getParentDirectory();
            proc.addFiles (res);
            refresh();
        });
    }

    void organiseMenu()
    {
        juce::PopupMenu m;
        m.addItem (1, "Sort by name");
        m.addItem (2, "Sort by loudness (loudest first)");
        m.addItem (3, "Remove missing / unreadable");
        m.addSeparator();
        m.addItem (4, "Remove all");
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&organiseBtn), [this] (int r)
        {
            if (r == 1) proc.sortTracks (false);
            if (r == 2) proc.sortTracks (true);
            if (r == 3)
            {
                auto snap = proc.getTracksSnapshot();
                for (int i = (int) snap.size() - 1; i >= 0; --i)
                    if (snap[(size_t) i]->state.load() == RefTrack::Failed) proc.removeTrack (i);
            }
            if (r == 4) proc.removeAllTracks();
            refresh();
        });
    }

    RefDeckProcessor& proc;
    juce::Viewport viewport;
    TrackRows rows;
    juce::TextButton addFilesBtn { "+ Files" }, addFolderBtn { "+ Folder" }, organiseBtn { "Organise" };
    std::unique_ptr<juce::FileChooser> chooser;
    juce::File lastDir { juce::File::getSpecialLocation (juce::File::userMusicDirectory) };
};
