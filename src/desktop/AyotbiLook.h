#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace ayotbi::desktop {

// The single look for the desktop app. Components rely on it instead of setting colours one by one.
class AyotbiLook : public juce::LookAndFeel_V4 {
public:
    AyotbiLook();
    juce::Typeface::Ptr getTypefaceForFont(const juce::Font&) override;

    juce::Font getTextButtonFont(juce::TextButton&, int buttonHeight) override;
    void drawButtonBackground(juce::Graphics&, juce::Button&, const juce::Colour& backgroundColour,
        bool highlighted, bool down) override;
    void drawComboBox(juce::Graphics&, int width, int height, bool down, int buttonX, int buttonY, int buttonW, int buttonH,
        juce::ComboBox&) override;
    juce::Font getComboBoxFont(juce::ComboBox&) override;
    juce::Font getPopupMenuFont() override;
    juce::Font getLabelFont(juce::Label&) override;
    juce::Font getMenuBarFont(juce::MenuBarComponent&, int itemIndex, const juce::String& itemText) override;
    void drawMenuBarBackground(juce::Graphics&, int width, int height, bool isMouseOverBar, juce::MenuBarComponent&) override;
    void drawPopupMenuBackground(juce::Graphics&, int width, int height) override;
#if JUCE_MAC
    void preparePopupMenuWindow(juce::Component&) override;
    void drawPopupMenuBackgroundWithOptions(juce::Graphics&, int width, int height, const juce::PopupMenu::Options&) override;
#endif
    int getDefaultScrollbarWidth() override { return 10; }
    void drawScrollbar(juce::Graphics&, juce::ScrollBar&, int x, int y, int width, int height, bool vertical,
        int thumbStart, int thumbSize, bool mouseOver, bool down) override;
    void fillTextEditorBackground(juce::Graphics&, int width, int height, juce::TextEditor&) override;
    void drawTextEditorOutline(juce::Graphics&, int width, int height, juce::TextEditor&) override;
    void drawTooltip(juce::Graphics&, const juce::String& text, int width, int height) override;
    juce::Rectangle<int> getTooltipBounds(const juce::String& text, juce::Point<int> screenPosition, juce::Rectangle<int> parentArea) override;
};

// Flat text tabs with an accent underline for the active one.
class TabLook final : public AyotbiLook {
public:
    void drawButtonBackground(juce::Graphics&, juce::Button&, const juce::Colour&, bool highlighted, bool down) override;
    void drawButtonText(juce::Graphics&, juce::TextButton&, bool highlighted, bool down) override;
};

}
