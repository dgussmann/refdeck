#pragma once
#include <JuceHeader.h>

namespace Theme
{
    const juce::Colour bg        { 0xff121419 };
    const juce::Colour panel     { 0xff1b1e25 };
    const juce::Colour panelHi   { 0xff252933 };
    const juce::Colour grid      { 0xff2c313b };
    const juce::Colour text      { 0xffd9dde5 };
    const juce::Colour textDim   { 0xff8a919e };
    const juce::Colour streamA   { 0xff3d8bff }; // your mix
    const juce::Colour streamB   { 0xffff8a2a }; // reference
    const juce::Colour cue       { 0xffffd23f };
    const juce::Colour loop      { 0xff3ccf91 };
    const juce::Colour filter    { 0xffb57bff };
    const juce::Colour warn      { 0xffff5a5a };

    inline juce::Font font (float h, bool bold = false)
    {
        return juce::Font (juce::FontOptions (h, bold ? juce::Font::bold : juce::Font::plain));
    }

    inline juce::String formatLufs (float v) { return v <= -99.0f ? juce::String ("--.-") : juce::String (v, 1); }
    inline juce::String formatDb (float v, bool sign = true)
    {
        if (v <= -99.0f) return "-inf";
        return (sign && v > 0 ? "+" : "") + juce::String (v, 1);
    }
    inline juce::String formatHz (double hz)
    {
        return hz >= 1000.0 ? juce::String (hz / 1000.0, hz >= 10000.0 ? 1 : 2) + " kHz" : juce::String ((int) std::lround (hz)) + " Hz";
    }
    inline juce::String formatTime (double s)
    {
        if (s < 0) s = 0;
        const int m = (int) (s / 60.0);
        return juce::String (m) + ":" + juce::String (s - m * 60.0, 1).paddedLeft ('0', 4);
    }
}

class RefDeckLookAndFeel : public juce::LookAndFeel_V4
{
public:
    RefDeckLookAndFeel()
    {
        using namespace juce;
        setColour (ResizableWindow::backgroundColourId, Theme::bg);
        setColour (TextButton::buttonColourId, Theme::panelHi);
        setColour (TextButton::buttonOnColourId, Theme::panelHi.brighter (0.25f));
        setColour (TextButton::textColourOffId, Theme::text);
        setColour (TextButton::textColourOnId, Colours::white);
        setColour (ComboBox::backgroundColourId, Theme::panelHi);
        setColour (ComboBox::outlineColourId, Theme::grid);
        setColour (ComboBox::textColourId, Theme::text);
        setColour (ComboBox::arrowColourId, Theme::textDim);
        setColour (PopupMenu::backgroundColourId, Theme::panel);
        setColour (PopupMenu::textColourId, Theme::text);
        setColour (PopupMenu::highlightedBackgroundColourId, Theme::panelHi.brighter (0.2f));
        setColour (Label::textColourId, Theme::text);
        setColour (Slider::thumbColourId, Theme::text);
        setColour (Slider::trackColourId, Theme::grid);
        setColour (Slider::backgroundColourId, Theme::panelHi);
        setColour (Slider::textBoxTextColourId, Theme::text);
        setColour (Slider::textBoxOutlineColourId, Colours::transparentBlack);
        setColour (ScrollBar::thumbColourId, Theme::grid.brighter (0.2f));
        setColour (ToggleButton::textColourId, Theme::text);
        setColour (ToggleButton::tickColourId, Theme::text);
    }

    void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour& bgCol, bool over, bool down) override
    {
        auto r = b.getLocalBounds().toFloat().reduced (0.5f);
        auto c = b.getToggleState() ? b.findColour (juce::TextButton::buttonOnColourId) : bgCol;
        if (over) c = c.brighter (0.08f);
        if (down) c = c.brighter (0.15f);
        g.setColour (c);
        g.fillRoundedRectangle (r, 4.0f);
        g.setColour (Theme::grid.brighter (0.1f));
        g.drawRoundedRectangle (r, 4.0f, 1.0f);
    }

    juce::Font getTextButtonFont (juce::TextButton&, int h) override { return Theme::font (juce::jmin (15.0f, h * 0.5f)); }
    juce::Font getComboBoxFont (juce::ComboBox& c) override { return Theme::font (juce::jmin (14.0f, c.getHeight() * 0.5f)); }
    juce::Font getPopupMenuFont() override { return Theme::font (14.0f); }
    juce::Font getLabelFont (juce::Label& l) override { return l.getFont(); }
};
