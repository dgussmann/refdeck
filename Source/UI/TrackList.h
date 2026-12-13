#pragma once
#include "Theme.h"
#include "../PluginProcessor.h"

// Reference playlist: click = select, double-click = select and listen (B), drag = reorder, x = remove.
class TrackRows : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit TrackRows (RefDeckProcessor& p) : proc (p)
    {
        setTooltip ("Click a track to hear it (B); click the selected track again to flip A/B; Shift-click selects without switching. "
                    "Drag to reorder. Gain box: drag up/down (Shift = fine), double-click to reset. Right-click for more.");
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
            const char* modeNames[] = { "Sync", "Latch", "Cue", "Manual" };
            if (st == RefTrack::Loading) { info = "loading + analysing..."; g.setColour (Theme::textDim); }
            else if (st == RefTrack::Failed) { info = t.file.existsAsFile() ? "could not read file" : "file missing"; g.setColour (Theme::warn); }
            else
            {
                info = Theme::formatLufs (t.lufs.load()) + " LUFS   " + Theme::formatDb (t.truePeak.load()) + " dBTP   " + Theme::formatTime (t.lengthSec.load())
                       + "   " + modeNames[juce::jlimit (0, 3, t.playMode.load())]
                       + (t.storage.load() == 1 ? "   RAM" : t.storage.load() == 2 ? "   Disk" : "");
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
        dragFrom = r; dropAt = -1;   // selection happens on mouse-up, unless this turns into a drag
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

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (gainRow >= 0) { gainRow = -1; return; }
        if (dragFrom >= 0 && dropAt >= 0)
        {
            int to = dropAt > dragFrom ? dropAt - 1 : dropAt;
            proc.moveTrack (dragFrom, to);
        }
        else if (dragFrom >= 0 && e.getNumberOfClicks() < 2)
        {
            // click: select and listen (B); click the selected track again: flip A/B; Shift-click: select only
            const int r = dragFrom;
            if (e.mods.isShiftDown()) proc.selectTrack (r);
            else if (r == proc.getSelectedIndex()) proc.setMonitorB (! proc.isMonitoringB());
            else { proc.selectTrack (r); proc.setMonitorB (true); }
        }
        dragFrom = dropAt = -1;
        refresh();
    }

private:
    int rowAt (int y) const { const int r = y / rowH; return r >= 0 && r < (int) tracks.size() ? r : -1; }

    void showRowMenu (int r)
    {
        auto tr = proc.getTrack (r);
        if (tr == nullptr) return;
        juce::PopupMenu m, modes;
        const char* modeNames[] = { "Sync", "Latch", "Cue", "Manual" };
        for (int k = 0; k < 4; ++k) modes.addItem (20 + k, modeNames[k], true, tr->playMode.load() == k);
        modes.addSeparator();
        modes.addItem (30, "Apply the selected track's mode to all tracks");
        m.addItem (1, "Listen to this reference (B)");
        m.addSubMenu ("Playback mode", modes);
        m.addItem (3, "Show file in Finder", tr->file.existsAsFile());
        m.addItem (6, tr->file.existsAsFile() ? "Replace file..." : "Locate missing file...");
        m.addItem (5, "Reset gain to 0 dB");
        m.addItem (7, "Clear track settings (cues, loop, gain, mode)");
        juce::PopupMenu storage;
        storage.addItem (40, juce::String ("Follow Settings (") + (proc.streamFromDisk.load() ? "stream from disk)" : "RAM)"), true, tr->storage.load() == 0);
        storage.addItem (41, "Keep in RAM", true, tr->storage.load() == 1);
        storage.addItem (42, "Stream from disk", true, tr->storage.load() == 2);
        m.addSubMenu ("Storage", storage);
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
            if (res == 7) proc.clearTrackSettings (r);
            if (res >= 20 && res < 24) proc.setTrackPlayMode (r, (PlayMode) (res - 20));
            if (res == 30) proc.applyPlayModeToAll();
            if (res >= 40 && res <= 42) proc.setTrackStorage (r, res - 40);
            if (res == 6 && onReplace) onReplace (r);
            refresh();
        });
    }

    RefDeckProcessor& proc;
    std::vector<RefTrackPtr> tracks;
public:
    std::function<void (int)> onReplace;    // pick a new file for a row (the editor asks whether to keep its settings)
private:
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
        for (auto* b : { &addFilesBtn, &addFolderBtn, &organiseBtn, &setsBtn }) addAndMakeVisible (b);
        setsBtn.setTooltip ("Reference sets: save this list of references (with cues, loops, gains and modes) and load it in any project");
        setsBtn.onClick = [this] { setsMenu(); };
        rows.onReplace = [this] (int r) { if (onReplace) onReplace (r); };
        addFilesBtn.onClick = [this] { chooseFiles (false); };
        addFolderBtn.onClick = [this] { chooseFiles (true); };
        organiseBtn.onClick = [this] { organiseMenu(); };
    }

    void refresh() { rows.setSize (viewport.getMaximumVisibleWidth(), rows.getHeight()); rows.refresh(); }

    // which reference row is under a point in this component (-1 = none)
    int rowAtEditorPoint (juce::Point<int> p)
    {
        auto inRows = rows.getLocalPoint (this, p);
        if (! viewport.getBounds().contains (p) || inRows.y < 0) return -1;
        const int r = inRows.y / TrackRows::rowH;
        return r < proc.getNumTracks() ? r : -1;
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (Theme::panel); g.fillRoundedRectangle (getLocalBounds().toFloat(), 6);
        g.setColour (Theme::textDim); g.setFont (Theme::font (12.0f, true));
        auto head = getLocalBounds().reduced (10, 6).removeFromTop (18).withTrimmedRight (52);
        const juce::String status = proc.archiveStatus.isNotEmpty() ? proc.archiveStatus
                                  : proc.currentSetName.isNotEmpty() ? proc.currentSetName : juce::String();
        g.drawText ("REFERENCES", head, juce::Justification::left);
        if (status.isNotEmpty())
        {
            g.setColour (proc.archiveStatus.isNotEmpty() ? Theme::cue : Theme::text);
            g.setFont (Theme::font (12.0f));
            g.drawText (status, head.withTrimmedLeft (90), juce::Justification::right, true);
        }
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (6);
        setsBtn.setBounds (r.getRight() - 50, r.getY() + 1, 48, 20);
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

    void setsMenu()
    {
        juce::PopupMenu m, browse;
        setFiles.clear();
        std::function<void (juce::PopupMenu&, const juce::File&)> addDir = [&] (juce::PopupMenu& menu, const juce::File& dir)
        {
            auto subs = dir.findChildFiles (juce::File::findDirectories, false);
            subs.sort();
            for (auto& d : subs) { juce::PopupMenu sm; addDir (sm, d); menu.addSubMenu (d.getFileName(), sm); }
            auto files = dir.findChildFiles (juce::File::findFiles, false, "*.refdeckset");
            files.sort();
            for (auto& f : files)
            {
                setFiles.add (f);
                menu.addItem (1000 + setFiles.size() - 1, f.getFileNameWithoutExtension(), true, f == proc.currentSetFile);
            }
        };
        addDir (browse, RefDeckProcessor::setsFolder());
        const bool named = proc.currentSetFile.existsAsFile();
        m.addItem (1, "New set (clear the list)");
        m.addItem (2, "Open set...");
        m.addSubMenu ("Sets", browse, setFiles.size() > 0);
        m.addSeparator();
        m.addItem (3, named ? "Save \"" + proc.currentSetName + "\"" : juce::String ("Save set..."), proc.getNumTracks() > 0);
        m.addItem (4, "Save set as...", proc.getNumTracks() > 0);
        m.addItem (5, "New folder...");
        m.addItem (6, "Show sets folder in Finder");
        m.addSeparator();
        m.addItem (7, "Import folder contents (replaces the list)...");
        m.addItem (8, "Create archive (set + copies of the audio)...", proc.getNumTracks() > 0 && ! proc.archiving.load());
        m.addItem (9, "Locate missing files...", proc.countMissing() > 0);
        m.addSeparator();
        m.addItem (10, "Open default set", RefDeckProcessor::defaultSetFile().existsAsFile());
        m.addItem (11, "Save as default set", proc.getNumTracks() > 0);
        m.addItem (12, "Load the default set in new instances", true, RefDeckProcessor::loadDefaultSetInNewInstances());
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&setsBtn), [this] (int r)
        {
            if (r == 1) { proc.removeAllTracks(); proc.currentSetName.clear(); proc.currentSetFile = juce::File(); }
            if (r == 2) chooseSet (false);
            if (r == 3) { if (proc.currentSetFile.existsAsFile()) proc.saveSet (proc.currentSetFile); else chooseSet (true); }
            if (r == 4) chooseSet (true);
            if (r == 5) newFolder();
            if (r == 6) RefDeckProcessor::setsFolder().revealToUser();
            if (r == 7) importFolder();
            if (r == 8) archive();
            if (r == 9 && onLocateMissing) onLocateMissing();
            if (r == 10) proc.loadSet (RefDeckProcessor::defaultSetFile());
            if (r == 11) { const auto name = proc.currentSetName; const auto file = proc.currentSetFile;
                           proc.saveSet (RefDeckProcessor::defaultSetFile()); proc.currentSetName = name; proc.currentSetFile = file; }
            if (r == 12) RefDeckProcessor::setLoadDefaultSetInNewInstances (! RefDeckProcessor::loadDefaultSetInNewInstances());
            if (r >= 1000 && r - 1000 < setFiles.size()) proc.loadSet (setFiles[r - 1000]);
            refresh(); repaint();
        });
    }

    void chooseSet (bool save)
    {
        auto start = proc.currentSetFile.existsAsFile() ? proc.currentSetFile : RefDeckProcessor::setsFolder().getChildFile ("My references.refdeckset");
        chooser = std::make_unique<juce::FileChooser> (save ? "Save reference set" : "Open reference set", start, "*.refdeckset");
        const auto flags = save ? (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting)
                                : (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles);
        chooser->launchAsync (flags, [this, save] (const juce::FileChooser& fc)
        {
            auto f = fc.getResult();
            if (f == juce::File()) return;
            if (save) proc.saveSet (f.withFileExtension ("refdeckset"));
            else proc.loadSet (f);
            refresh(); repaint();
        });
    }

    void newFolder()
    {
        auto* w = new juce::AlertWindow ("New folder", "Folder name for reference sets:", juce::MessageBoxIconType::NoIcon, this);
        w->addTextEditor ("name", "My folder");
        w->addButton ("Create", 1, juce::KeyPress (juce::KeyPress::returnKey));
        w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        w->enterModalState (true, juce::ModalCallbackFunction::create ([w] (int r)
        {
            if (r == 1) RefDeckProcessor::setsFolder().getChildFile (juce::File::createLegalFileName (w->getTextEditorContents ("name"))).createDirectory();
        }), true);
    }

    void importFolder()
    {
        chooser = std::make_unique<juce::FileChooser> ("Import a folder (replaces the current list)", lastDir);
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories, [this] (const juce::FileChooser& fc)
        {
            auto d = fc.getResult();
            if (! d.isDirectory()) return;
            lastDir = d;
            proc.removeAllTracks();
            proc.currentSetName = d.getFileName();
            proc.currentSetFile = juce::File();
            proc.addFolder (d);
            proc.selectTrack (0);
            refresh(); repaint();
        });
    }

    void archive()
    {
        chooser = std::make_unique<juce::FileChooser> ("Choose where to create the archive folder", lastDir);
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories, [this] (const juce::FileChooser& fc)
        {
            auto d = fc.getResult();
            if (! d.isDirectory()) return;
            const auto name = proc.currentSetName.isNotEmpty() ? proc.currentSetName : juce::String ("RefDeck set");
            auto dest = d.getChildFile (juce::File::createLegalFileName (name) + " archive").getNonexistentSibling();
            dest.createDirectory();
            proc.archiveSet (dest, [this] (juce::String msg) { lastMessage = msg; repaint(); });
        });
    }

public:
    std::function<void()> onLocateMissing;
    std::function<void (int)> onReplace;
    juce::String lastMessage;
private:
    RefDeckProcessor& proc;
    juce::Viewport viewport;
    TrackRows rows;
    juce::TextButton addFilesBtn { "+ Files" }, addFolderBtn { "+ Folder" }, organiseBtn { "Organise" }, setsBtn { "Sets" };
    juce::Array<juce::File> setFiles;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::File lastDir { juce::File::getSpecialLocation (juce::File::userMusicDirectory) };
};
