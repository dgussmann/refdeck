#pragma once
#include "Theme.h"
#include "../PluginProcessor.h"

// Overlay shown when references in a session or set can't be found.
//   Locate: pick each file by hand.  Search in folder: scan a folder (and its sub-folders) for the missing names.
//   Remove missing: drop them from the list.  Skip: close and deal with it later (Sets > Locate missing files).
class MissingFilesPanel : public juce::Component, private juce::Timer
{
public:
    explicit MissingFilesPanel (RefDeckProcessor& p) : proc (p)
    {
        for (auto* b : { &searchBtn, &removeBtn, &skipBtn, &cancelSearchBtn }) addAndMakeVisible (b);
        searchBtn.onClick = [this] { chooseSearchFolder(); };
        removeBtn.onClick = [this]
        {
            auto snap = proc.getTracksSnapshot();
            for (int i = (int) snap.size() - 1; i >= 0; --i)
                if (snap[(size_t) i]->state.load() == RefTrack::Failed && ! snap[(size_t) i]->file.existsAsFile()) proc.removeTrack (i);
            close();
        };
        skipBtn.onClick = [this] { close(); };
        cancelSearchBtn.onClick = [this] { stopSearch(); };
        cancelSearchBtn.setVisible (false);
    }

    ~MissingFilesPanel() override { stopSearch(); }

    std::function<void()> onClose;

    void open()
    {
        refreshList();
        setVisible (true);
        toFront (true);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colours::black.withAlpha (0.55f));
        g.setColour (Theme::panel);
        g.fillRoundedRectangle (box.toFloat(), 8);
        g.setColour (Theme::grid);
        g.drawRoundedRectangle (box.toFloat(), 8, 1);
        auto r = box.reduced (18, 14);
        g.setColour (Theme::text); g.setFont (Theme::font (17.0f, true));
        g.drawText (juce::String (missing.size()) + " reference file" + (missing.size() == 1 ? "" : "s") + " can't be found", r.removeFromTop (26), juce::Justification::left);
        g.setColour (Theme::textDim); g.setFont (Theme::font (13.0f));
        g.drawText (status.isNotEmpty() ? status : juce::String ("Locate each file, or search a folder where they might be."), r.removeFromTop (20), juce::Justification::left);
        r.removeFromTop (6);
        g.setFont (Theme::font (13.0f));
        for (int i = 0; i < missing.size() && i < kMaxRows; ++i)
        {
            auto row = rowArea (i);
            auto t = proc.getTrack (missing[i]);
            if (t == nullptr) continue;
            const bool fixed = t->file.existsAsFile();
            g.setColour (fixed ? Theme::loop : Theme::text);
            g.drawText (t->name, row.removeFromTop (row.getHeight() / 2).withTrimmedRight (90), juce::Justification::bottomLeft, true);
            g.setColour (Theme::textDim); g.setFont (Theme::font (11.5f));
            g.drawText (fixed ? "found: " + t->file.getFullPathName() : t->file.getFullPathName(), row.withTrimmedRight (90), juce::Justification::topLeft, true);
            g.setFont (Theme::font (13.0f));
        }
        if (missing.size() > kMaxRows)
        {
            g.setColour (Theme::textDim);
            g.drawText ("and " + juce::String (missing.size() - kMaxRows) + " more", rowArea (kMaxRows), juce::Justification::left);
        }
    }

    void resized() override
    {
        const int rows = juce::jmin (kMaxRows, juce::jmax (1, missing.size())) + (missing.size() > kMaxRows ? 1 : 0);
        const int h = 80 + rows * 38 + 50;
        box = getLocalBounds().withSizeKeepingCentre (juce::jmin (620, getWidth() - 40), juce::jmin (h, getHeight() - 40));
        auto buttons = box.reduced (18, 14).removeFromBottom (30);
        skipBtn.setBounds (buttons.removeFromRight (90)); buttons.removeFromRight (8);
        removeBtn.setBounds (buttons.removeFromRight (140)); buttons.removeFromRight (8);
        searchBtn.setBounds (buttons.removeFromLeft (150));
        buttons.removeFromLeft (8);
        cancelSearchBtn.setBounds (buttons.removeFromLeft (120));
        for (int i = 0; i < locateBtns.size(); ++i)
            locateBtns[i]->setBounds (rowArea (i).removeFromRight (80).withSizeKeepingCentre (80, 24));
    }

    void mouseDown (const juce::MouseEvent&) override {}   // swallow clicks on the backdrop

private:
    static constexpr int kMaxRows = 8;

    juce::Rectangle<int> rowArea (int i) const
    {
        auto r = box.reduced (18, 14);
        r.removeFromTop (52);
        return r.removeFromTop (38 * (i + 1)).removeFromBottom (38).reduced (0, 2);
    }

    void refreshList()
    {
        missing.clear();
        auto snap = proc.getTracksSnapshot();
        for (int i = 0; i < (int) snap.size(); ++i)
            if (snap[(size_t) i]->state.load() == RefTrack::Failed && ! snap[(size_t) i]->file.existsAsFile()) missing.add (i);
        locateBtns.clear();
        for (int i = 0; i < missing.size() && i < kMaxRows; ++i)
        {
            auto* b = locateBtns.add (new juce::TextButton ("Locate..."));
            const int trackIndex = missing[i];
            b->onClick = [this, trackIndex] { locate (trackIndex); };
            addAndMakeVisible (b);
        }
        resized();
        repaint();
        if (missing.isEmpty() && isVisible()) close();
    }

    void locate (int trackIndex)
    {
        auto t = proc.getTrack (trackIndex);
        if (t == nullptr) return;
        chooser = std::make_unique<juce::FileChooser> ("Locate " + t->file.getFileName(), lastDir, proc.getFormats().getWildcardForAllFormats());
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this, trackIndex] (const juce::FileChooser& fc)
        {
            auto f = fc.getResult();
            if (! f.existsAsFile()) return;
            lastDir = f.getParentDirectory();
            proc.relinkTrack (trackIndex, f);
            status = "Relinked " + f.getFileName();
            refreshList();
        });
    }

    void chooseSearchFolder()
    {
        chooser = std::make_unique<juce::FileChooser> ("Search a folder (and its sub-folders) for the missing files", lastDir);
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories, [this] (const juce::FileChooser& fc)
        {
            auto d = fc.getResult();
            if (! d.isDirectory()) return;
            lastDir = d;
            startSearch (d);
        });
    }

    // Background search: one pass over the folder tree, matching file names
    struct SearchThread : juce::Thread
    {
        SearchThread (juce::File d, juce::StringArray n) : juce::Thread ("RefDeck missing-file search"), dir (d), names (n) {}
        void run() override
        {
            for (const auto& entry : juce::RangedDirectoryIterator (dir, true, "*", juce::File::findFiles))
            {
                if (threadShouldExit()) return;
                ++scanned;
                const auto name = entry.getFile().getFileName();
                const int idx = names.indexOf (name, true);
                if (idx >= 0)
                {
                    const juce::ScopedLock sl (lock);
                    found.set (idx, entry.getFile());
                }
            }
            finished = true;
        }
        juce::File dir;
        juce::StringArray names;
        juce::CriticalSection lock;
        juce::HashMap<int, juce::File> found;
        std::atomic<int> scanned { 0 };
        std::atomic<bool> finished { false };
    };

    void startSearch (const juce::File& d)
    {
        stopSearch();
        juce::StringArray names;
        searchTracks.clear();
        for (int i : missing)
            if (auto t = proc.getTrack (i)) { names.add (t->file.getFileName()); searchTracks.add (i); }
        search = std::make_unique<SearchThread> (d, names);
        search->startThread();
        cancelSearchBtn.setVisible (true);
        searchBtn.setEnabled (false);
        startTimerHz (10);
    }

    void stopSearch()
    {
        stopTimer();
        if (search != nullptr) { search->stopThread (4000); search.reset(); }
        cancelSearchBtn.setVisible (false);
        searchBtn.setEnabled (true);
    }

    void timerCallback() override
    {
        if (search == nullptr) { stopTimer(); return; }
        status = "Searching... " + juce::String (search->scanned.load()) + " files checked";
        if (search->finished.load())
        {
            int relinked = 0;
            {
                const juce::ScopedLock sl (search->lock);
                for (juce::HashMap<int, juce::File>::Iterator it (search->found); it.next();)
                {
                    proc.relinkTrack (searchTracks[it.getKey()], it.getValue());
                    ++relinked;
                }
            }
            const int checked = search->scanned.load();
            stopSearch();
            status = "Found " + juce::String (relinked) + " of " + juce::String (searchTracks.size()) + " (" + juce::String (checked) + " files checked)";
            refreshList();
        }
        repaint();
    }

    void close()
    {
        stopSearch();
        setVisible (false);
        if (onClose) onClose();
    }

    RefDeckProcessor& proc;
    juce::Array<int> missing, searchTracks;
    juce::OwnedArray<juce::TextButton> locateBtns;
    juce::TextButton searchBtn { "Search in folder..." }, removeBtn { "Remove missing" }, skipBtn { "Skip" }, cancelSearchBtn { "Cancel search" };
    std::unique_ptr<juce::FileChooser> chooser;
    std::unique_ptr<SearchThread> search;
    juce::File lastDir { juce::File::getSpecialLocation (juce::File::userMusicDirectory) };
    juce::String status;
    juce::Rectangle<int> box;
};
