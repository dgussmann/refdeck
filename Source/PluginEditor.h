#pragma once
#include <JuceHeader.h>
#include "PluginProcessor.h"
#include "Analyser.h"
#include "UI/Theme.h"
#include "UI/AnalyserView.h"
#include "UI/TrackList.h"
#include "UI/WaveformView.h"
#include "UI/Panels.h"
#include "UI/PlaybackView.h"
#include "UI/MissingFiles.h"
#include "UI/AlignPanel.h"
#include "UI/ReportView.h"
#include "UI/PhasingView.h"
#include "UI/LanesView.h"
#include "UI/SourcesPanel.h"

class RefDeckEditor : public juce::AudioProcessorEditor,
                      public juce::FileDragAndDropTarget,
                      private juce::Timer,
                      private juce::ChangeListener
{
public:
    void openAlignPanel();
    explicit RefDeckEditor (RefDeckProcessor&);
    ~RefDeckEditor() override;

    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    void resized() override;

    bool isInterestedInFileDrag (const juce::StringArray&) override { return true; }
    void fileDragEnter (const juce::StringArray&, int, int) override { dragHover = true; repaint(); }
    void fileDragExit (const juce::StringArray&) override { dragHover = false; repaint(); }
    void filesDropped (const juce::StringArray& files, int, int) override;

    bool keyPressed (const juce::KeyPress&) override;

private:
    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;

    void setPage (Page p);
    void updateModeControls();
    void updateABButtons();
    void showSettingsMenu();
    void setUiSize (int sizeIndex);
    void setCompact (bool c);
    void saveUiState();
    void loadUiState();
    void doMatch();

    RefDeckProcessor& proc;
    RefDeckLookAndFeel lnf;
    juce::TooltipWindow tooltips { this, 600 };
    Analyser analyser;

    // top bar
    juce::TextButton aBtn { "A" }, bBtn { "B" };
    juce::ComboBox modeBox;
    juce::TextButton playBtn { "Play" }, syncHereBtn { "Sync here" }, prevBtn { "<" }, nextBtn { ">" }, rewindBtn { "Rewind" };
    juce::ComboBox matchModeBox;
    juce::TextButton matchBtn { "Match loudness" }, clearMatchBtn { "Clear" }, resetMetersBtn { "Reset meters" };
    juce::TextButton matchOnBtn { "Match all: ON" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> matchOnAtt;
    juce::TextButton settingsBtn { "Settings" }, compactBtn { "Compact" };
    juce::Label matchInfo;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> modeAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> playAtt;

    // analysis header
    juce::OwnedArray<juce::TextButton> pageBtns;
    juce::ComboBox styleBox, layoutBox, rangeBox, holdBox, weightBox;
    juce::ComboBox imgRangeBox, envHoldBox, zoomLoBox, zoomHiBox;   // Stereo Image page (Hold + zoom also on Correlation)
    juce::ComboBox corrViewBox, histWindowBox;                      // Correlation page (window also Dynamics / Loudness)
    juce::TextButton corrRangeBtn { "Range" };
    juce::ComboBox topBox;                                          // spectrum Zoom dB top (driven by the Zoom menu)
    juce::TextButton sourcesBtn { "Sources" };
    juce::TextButton linesBtn { "Lines" }, zoomBtn { "Zoom" }, freezeBtn { "Freeze" }, latchBtn { "Latch" };
    juce::ComboBox dynViewBox, psrTargetBox, loudTargetBox;
    juce::TextButton postFilterBtn { "Filtered" }, autoScaleBtn { "Auto scale" };
    juce::TextButton histIBtn { "I" }, histSBtn { "S" }, histMBtn { "M" };
    int pageLayout[10] = { 2, 2, 2, 2, 2, 2, 2, 2, 2, 2 };   // Single / Dual / Layered remembered per page
    bool latchedPause = false;
    void showLinesMenu();
    void showZoomMenu();
    void showAnalysisSettings (juce::PopupMenu& m);
    void editMultiBandEdges();
    juce::TextButton showABtn { "A" }, showBBtn { "B" };

    // compact view
    juce::ComboBox compactTrackBox;
    juce::Label compactReadout;

    AnalyserView analyserView { proc, analyser };
    TrackList trackList { proc };
    WaveformView waveform { proc };
    MeterPanel meters { proc };
    FilterBar filterBar { proc, analyserView };
    PlaybackView playbackView { proc };
    ReportView reportView { proc };
    PhasingView phasingView { proc };
    LanesView lanesView { proc };
    SourcesPanel sourcesPanel { proc, analyserView };
    void setSources (bool on);
    int reportTick = 0;
    juce::TextButton loopBtn { "Loop" };
    CueButtons cueBtns { proc };
    // compact view extras
    CueButtons compactCues { proc };
    juce::Slider compactFaderA, compactFaderB;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> compactAttA, compactAttB;
    MissingFilesPanel missingPanel { proc };
    AlignPanel alignPanel { proc };
    int shownMissingGen = 0;
    int lastPageParam = -1, lastSizeParam = -1, lastCompactParam = -1;
    void askReplace (int row, const juce::File& f);
    void chooseReplacement (int row);
    void customTarget();

    Page page = Page::Spectrum;
    int pageStyle[10] = { 0, 2, 1, 4, 0, 0, 0, 0, 0, 0 };   // graph style per page (indexed by Page)
    int uiSize = 1;
    bool compact = false, dragHover = false, loadingUi = false, showLogo = true;
    int lastNumTracks = -1, lastSelected = -2;
    juce::String matchMessage;
    float shownTarget = 0.0f;
    void updateMatchModeLabels();
    juce::Rectangle<int> topBar, analysisHeader, bottomStrip;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RefDeckEditor)
};
