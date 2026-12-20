// RefDeck Send: put it on a track (last in the chain) and it streams that track's audio to the RefDeck on the
// master through the shared send bus, so the Phasing page can compare tracks with each other.
// Audio passes through unchanged and no latency is added.

#include <JuceHeader.h>
#include "../Bus/SendBus.h"

namespace
{
const juce::Colour kBg (0xff15171c), kPanel (0xff1e2128), kText (0xffe6e8ee), kDim (0xff9aa0ab), kGood (0xff4fc28b), kWarn (0xffe0a040);
}

class RefDeckSendProcessor : public juce::AudioProcessor
{
public:
    RefDeckSendProcessor()
        : AudioProcessor (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), true)
                                           .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
          writer (mapping.get())
    {
        writer.claim();
    }
    ~RefDeckSendProcessor() override { writer.release(); }

    // ---- names: from the host (Live passes the track name to VST3 / AU), or typed by the user ----
    void updateTrackProperties (const TrackProperties& p) override
    {
        const juce::ScopedLock sl (nameLock);
        if (p.name.has_value() && p.name->isNotEmpty()) hostName = *p.name;
        if (p.colourARGB.has_value()) colour = (uint32_t) *p.colourARGB;
        pushName();
    }
    juce::String displayName() const { const juce::ScopedLock sl (nameLock); return userName.isNotEmpty() ? userName : hostName; }
    juce::String hostTrackName() const { const juce::ScopedLock sl (nameLock); return hostName; }
    void setUserName (const juce::String& n) { { const juce::ScopedLock sl (nameLock); userName = n.trim(); } pushName(); }
    // Pre: this send sits first on the track, so RefDeck can compare the track before and after its devices
    bool isPre() const { return pre.load(); }
    void setPre (bool p) { pre.store (p); pushName(); }
    int slot() const { return writer.slotIndex(); }
    bool connected() const { return writer.connected(); }
    bool sending() const { return juce::Time::getMillisecondCounter() - lastSendMs.load() < 1000; }
    bool retryClaim() { return writer.claim(); }

    // ---- audio ----
    void prepareToPlay (double sr, int) override { rate = sr; writer.heartbeat (sr); }
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& l) const override
    {
        const auto in = l.getMainInputChannelSet(), out = l.getMainOutputChannelSet();
        return in == out && (in == juce::AudioChannelSet::stereo() || in == juce::AudioChannelSet::mono());
    }
    void processBlock (juce::AudioBuffer<float>& buf, juce::MidiBuffer&) override
    {
        juce::ScopedNoDenormals nd;
        const int n = buf.getNumSamples();
        writer.heartbeat (rate);
        if (auto* ph = getPlayHead())
            if (auto pos = ph->getPosition())
                if (pos->getIsPlaying())
                    if (auto t = pos->getTimeInSamples())
                    {
                        const float* L = buf.getReadPointer (0);
                        const float* R = buf.getNumChannels() > 1 ? buf.getReadPointer (1) : nullptr;
                        writer.write (L, R, n, *t);
                        lastSendMs.store (juce::Time::getMillisecondCounter());
                    }
    }

    // ---- boilerplate ----
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "RefDeck Send"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock& dest) override
    {
        juce::ValueTree v ("RefDeckSend");
        v.setProperty ("userName", displayName() == hostTrackName() ? juce::String() : userName, nullptr);
        v.setProperty ("hostName", hostTrackName(), nullptr);
        v.setProperty ("pre", isPre(), nullptr);
        juce::MemoryOutputStream mo (dest, false); v.writeToStream (mo);
    }
    void setStateInformation (const void* data, int size) override
    {
        auto v = juce::ValueTree::readFromData (data, (size_t) size);
        if (! v.isValid()) return;
        { const juce::ScopedLock sl (nameLock);
          userName = v.getProperty ("userName").toString();
          if (hostName.isEmpty()) hostName = v.getProperty ("hostName").toString();
          pre.store ((bool) v.getProperty ("pre", false)); }
        pushName();
    }

private:
    void pushName() { writer.setName ((displayName() + (isPre() ? " [pre]" : "")).toStdString(), colour); }
    std::atomic<bool> pre { false };

    refdeck::bus::Mapping mapping;
    refdeck::bus::Writer writer;
    double rate = 48000;
    juce::CriticalSection nameLock;
    juce::String hostName, userName;
    uint32_t colour = 0;
    std::atomic<juce::uint32> lastSendMs { 0 };
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RefDeckSendProcessor)
};

class RefDeckSendEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit RefDeckSendEditor (RefDeckSendProcessor& p) : AudioProcessorEditor (p), proc (p)
    {
        nameEdit.setText (proc.displayName(), false);
        nameEdit.setTextToShowWhenEmpty ("Track name (Live fills this in)", kDim);
        nameEdit.setColour (juce::TextEditor::backgroundColourId, kPanel);
        nameEdit.setColour (juce::TextEditor::textColourId, kText);
        nameEdit.setColour (juce::TextEditor::outlineColourId, kPanel.brighter (0.2f));
        nameEdit.onReturnKey = nameEdit.onFocusLost = [this] { proc.setUserName (nameEdit.getText() == proc.hostTrackName() ? juce::String() : nameEdit.getText()); };
        addAndMakeVisible (nameEdit);
        preBtn.setClickingTogglesState (true);
        preBtn.setToggleState (proc.isPre(), juce::dontSendNotification);
        preBtn.setColour (juce::TextButton::buttonColourId, kPanel);
        preBtn.setColour (juce::TextButton::buttonOnColourId, kWarn.withAlpha (0.6f));
        preBtn.setTooltip ("Post (normal): last on the track, sends what the track plays.  Pre: put this send FIRST on the track - "
                           "RefDeck's Lanes page then shows the track before and after its devices (what the chain does to peaks and density)");
        auto label = [this] { preBtn.setButtonText (preBtn.getToggleState() ? "Pre (before devices)" : "Post (after devices)"); };
        label();
        preBtn.onClick = [this, label] { proc.setPre (preBtn.getToggleState()); label(); };
        addAndMakeVisible (preBtn);
        setSize (360, 160);
        startTimerHz (4);
    }
    void paint (juce::Graphics& g) override
    {
        g.fillAll (kBg);
        g.setColour (kText); g.setFont (juce::FontOptions (17.0f, juce::Font::bold));
        g.drawText ("RefDeck Send", 14, 8, 220, 24, juce::Justification::centredLeft);
        g.setColour (kDim); g.setFont (juce::FontOptions (12.0f));
        g.drawText ("Track", 14, 38, 50, 24, juce::Justification::centredLeft);
        juce::String s; juce::Colour c = kDim;
        if (! proc.connected()) { s = "Not connected: all 64 send slots are in use (or shared memory is unavailable)"; c = kWarn; }
        else if (proc.sending()) { s = "Sending to RefDeck (slot " + juce::String (proc.slot() + 1) + ")"; c = kGood; }
        else s = "Ready (slot " + juce::String (proc.slot() + 1) + ") - sends while the song plays";
        g.setColour (kDim); g.drawText ("Position", 14, 70, 60, 24, juce::Justification::centredLeft);
        g.setColour (c); g.fillEllipse (14.0f, 111.0f, 9.0f, 9.0f);
        g.setColour (kText); g.drawFittedText (s, 30, 104, getWidth() - 44, 22, juce::Justification::centredLeft, 2);
        g.setColour (kDim); g.setFont (juce::FontOptions (11.0f));
        g.drawFittedText ("Open RefDeck on the master: Phasing shows how this track interacts with the others, Lanes its loudness and punch over the song.", 14, 130, getWidth() - 28, 26, juce::Justification::centredLeft, 2);
    }
    void resized() override { nameEdit.setBounds (64, 38, getWidth() - 78, 24); preBtn.setBounds (74, 70, 170, 24); }

private:
    void timerCallback() override
    {
        if (! proc.connected()) proc.retryClaim();
        if (! nameEdit.hasKeyboardFocus (true) && nameEdit.getText() != proc.displayName()) nameEdit.setText (proc.displayName(), false);
        repaint();
    }
    RefDeckSendProcessor& proc;
    juce::TextEditor nameEdit;
    juce::TextButton preBtn;
};

juce::AudioProcessorEditor* RefDeckSendProcessor::createEditor() { return new RefDeckSendEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new RefDeckSendProcessor(); }
