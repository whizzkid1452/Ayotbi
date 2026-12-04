#include "AyotbiLook.h"
#if JUCE_MAC
#include "MacWindowAppearance.h"
#endif
#include "WorkspaceColours.h"
#include <AyotbiBrandFonts.h>

namespace ayotbi::desktop {

using namespace workspaceColours;

#if JUCE_MAC
namespace {
constexpr auto popupCornerRadius = 8.0f;
}
#endif

juce::Typeface::Ptr AyotbiLook::getTypefaceForFont(const juce::Font& font)
{
    if (font.getTypefaceName() == juce::Font::getDefaultSansSerifFontName() && !font.isItalic()) {
        static const auto light = juce::Typeface::createSystemTypefaceFor(
            AyotbiBrandFonts::DaeguBukseongroLight_ttf, AyotbiBrandFonts::DaeguBukseongroLight_ttfSize);
        static const auto extraBold = juce::Typeface::createSystemTypefaceFor(
            AyotbiBrandFonts::DaeguBukseongroExtraBold_ttf, AyotbiBrandFonts::DaeguBukseongroExtraBold_ttfSize);
        const auto& selected = font.isBold() ? extraBold : light;

        if (selected != nullptr)
            return selected;
    }

    return juce::LookAndFeel_V4::getTypefaceForFont(font);
}

AyotbiLook::AyotbiLook()
{
    setColourScheme({ surface, background, surface, separator, text, raised, accentText, accent, text });

    setColour(juce::ResizableWindow::backgroundColourId, background);
    setColour(juce::DocumentWindow::backgroundColourId, background);
    setColour(juce::TextButton::buttonColourId, raised);
    setColour(juce::TextButton::buttonOnColourId, accent);
    setColour(juce::TextButton::textColourOffId, text);
    setColour(juce::TextButton::textColourOnId, accentText);
    setColour(juce::ToggleButton::textColourId, text);
    setColour(juce::ToggleButton::tickColourId, accent);
    setColour(juce::ToggleButton::tickDisabledColourId, disabled);
    setColour(juce::ComboBox::backgroundColourId, raised);
    setColour(juce::ComboBox::outlineColourId, separator);
    setColour(juce::ComboBox::textColourId, text);
    setColour(juce::ComboBox::arrowColourId, secondary);
    setColour(juce::ComboBox::focusedOutlineColourId, focusRing);
    setColour(juce::TextEditor::backgroundColourId, raised);
    setColour(juce::TextEditor::textColourId, text);
    setColour(juce::TextEditor::outlineColourId, separator);
    setColour(juce::TextEditor::focusedOutlineColourId, focusRing);
    setColour(juce::TextEditor::highlightColourId, accent.withAlpha(0.3f));
    setColour(juce::TextEditor::highlightedTextColourId, text);
    setColour(juce::CaretComponent::caretColourId, accent);
    setColour(juce::Label::textColourId, text);
    setColour(juce::Label::textWhenEditingColourId, text);
    setColour(juce::Label::backgroundWhenEditingColourId, raised);
    setColour(juce::Label::outlineWhenEditingColourId, focusRing);
    setColour(juce::ListBox::backgroundColourId, surface);
    setColour(juce::ListBox::textColourId, text);
    setColour(juce::ListBox::outlineColourId, separator);
    setColour(juce::ScrollBar::thumbColourId, hoverFill);
    setColour(juce::ScrollBar::trackColourId, juce::Colours::transparentBlack);
    setColour(juce::Slider::thumbColourId, accent);
    setColour(juce::Slider::trackColourId, accent.withAlpha(0.65f));
    setColour(juce::Slider::backgroundColourId, separator);
    setColour(juce::Slider::rotarySliderFillColourId, accent);
    setColour(juce::Slider::rotarySliderOutlineColourId, separator);
    setColour(juce::Slider::textBoxTextColourId, text);
    setColour(juce::Slider::textBoxBackgroundColourId, raised);
    setColour(juce::Slider::textBoxOutlineColourId, separator);
#if JUCE_MAC
    setColour(juce::PopupMenu::backgroundColourId, surface.withAlpha(0.5f));
#else
    setColour(juce::PopupMenu::backgroundColourId, surface);
#endif
    setColour(juce::PopupMenu::textColourId, text);
    setColour(juce::PopupMenu::headerTextColourId, secondary);
    setColour(juce::PopupMenu::highlightedBackgroundColourId, selectionFill);
    setColour(juce::PopupMenu::highlightedTextColourId, text);
    setColour(juce::TooltipWindow::backgroundColourId, raised);
    setColour(juce::TooltipWindow::textColourId, text);
    setColour(juce::TooltipWindow::outlineColourId, separator);
    setColour(juce::AlertWindow::backgroundColourId, surface);
    setColour(juce::AlertWindow::textColourId, text);
    setColour(juce::AlertWindow::outlineColourId, separator);
    setColour(juce::GroupComponent::outlineColourId, separator);
    setColour(juce::GroupComponent::textColourId, secondary);
    setColour(juce::ProgressBar::backgroundColourId, raised);
    setColour(juce::ProgressBar::foregroundColourId, accent);
    setColour(juce::TableHeaderComponent::backgroundColourId, surface);
    setColour(juce::TableHeaderComponent::textColourId, secondary);
    setColour(juce::TableHeaderComponent::outlineColourId, separator);
}

juce::Font AyotbiLook::getTextButtonFont(juce::TextButton&, int buttonHeight)
{
    return juce::Font(bodyFont().withHeight(juce::jmin(bodySize, static_cast<float>(buttonHeight) * 0.65f)));
}

void AyotbiLook::drawButtonBackground(juce::Graphics& g, juce::Button& button, const juce::Colour& backgroundColour,
    bool highlighted, bool down)
{
    const auto bounds = button.getLocalBounds().toFloat().reduced(0.5f);
    auto fill = backgroundColour;
    if (!button.isEnabled()) fill = fill.withMultipliedAlpha(0.45f);
    else if (down) fill = fill.brighter(0.18f);
    else if (highlighted) fill = fill.brighter(0.09f);

    g.setColour(fill);
    g.fillRoundedRectangle(bounds, 3.0f);
    if (button.hasKeyboardFocus(true) && button.isEnabled()) {
        g.setColour(focusRing.withAlpha(0.8f));
        g.drawRoundedRectangle(bounds, 3.0f, 1.0f);
    }
}

void AyotbiLook::drawComboBox(juce::Graphics& g, int width, int height, bool, int, int, int, int, juce::ComboBox& box)
{
    const auto bounds = juce::Rectangle<int>(width, height).toFloat().reduced(0.5f);
    g.setColour(box.findColour(juce::ComboBox::backgroundColourId).withMultipliedAlpha(box.isEnabled() ? 1.0f : 0.5f));
    g.fillRoundedRectangle(bounds, 3.0f);
    g.setColour(box.hasKeyboardFocus(true) ? focusRing : box.findColour(juce::ComboBox::outlineColourId));
    g.drawRoundedRectangle(bounds, 3.0f, 1.0f);

    const auto arrowX = static_cast<float>(width) - 14.0f;
    const auto centreY = static_cast<float>(height) / 2.0f;
    juce::Path arrow;
    arrow.startNewSubPath(arrowX, centreY - 2.0f);
    arrow.lineTo(arrowX + 4.0f, centreY + 2.0f);
    arrow.lineTo(arrowX + 8.0f, centreY - 2.0f);
    g.setColour(box.findColour(juce::ComboBox::arrowColourId).withMultipliedAlpha(box.isEnabled() ? 1.0f : 0.4f));
    g.strokePath(arrow, juce::PathStrokeType(1.4f));
}

juce::Font AyotbiLook::getComboBoxFont(juce::ComboBox&) { return juce::Font(bodyFont()); }
juce::Font AyotbiLook::getPopupMenuFont() { return juce::Font(labelFont()); }

juce::Font AyotbiLook::getLabelFont(juce::Label& label)
{
    return label.getFont();
}

juce::Font AyotbiLook::getMenuBarFont(juce::MenuBarComponent&, int, const juce::String&)
{
    return juce::Font(labelFont());
}

void AyotbiLook::drawMenuBarBackground(juce::Graphics& g, int, int, bool, juce::MenuBarComponent&)
{
    g.fillAll(surface);
}

void AyotbiLook::drawPopupMenuBackground(juce::Graphics& g, int width, int height)
{
    g.fillAll(findColour(juce::PopupMenu::backgroundColourId).withAlpha(1.0f));
    g.setColour(separator);
    g.drawRect(0, 0, width, height);
}

#if JUCE_MAC
void AyotbiLook::preparePopupMenuWindow(juce::Component& menu)
{
    if (menu.isOnDesktop() && juce::Desktop::canUseSemiTransparentWindows())
        styleMacPopupMenuBackdrop(menu, popupCornerRadius);
}

void AyotbiLook::drawPopupMenuBackgroundWithOptions(juce::Graphics& g, int width, int height,
    const juce::PopupMenu::Options& options)
{
    if (options.getParentComponent() != nullptr || !juce::Desktop::canUseSemiTransparentWindows()
        || !isMacPopupMenuTransparencyEnabled()) {
        drawPopupMenuBackground(g, width, height);
        return;
    }

    const auto bounds = juce::Rectangle<int>(width, height).toFloat().reduced(0.5f);

    g.setColour(findColour(juce::PopupMenu::backgroundColourId));
    g.fillRoundedRectangle(bounds, popupCornerRadius);

    g.setGradientFill(juce::ColourGradient(juce::Colours::white.withAlpha(0.30f), 0.0f, bounds.getY(),
        juce::Colours::white.withAlpha(0.12f), 0.0f, bounds.getBottom(), false));
    g.drawRoundedRectangle(bounds, popupCornerRadius, 1.0f);
}
#endif

void AyotbiLook::drawScrollbar(juce::Graphics& g, juce::ScrollBar& bar, int x, int y, int width, int height, bool vertical,
    int thumbStart, int thumbSize, bool mouseOver, bool down)
{
    juce::Rectangle<int> thumb = vertical ? juce::Rectangle<int>(x, thumbStart, width, thumbSize)
                                          : juce::Rectangle<int>(thumbStart, y, thumbSize, height);
    if (thumb.isEmpty()) return;

    auto colour = bar.findColour(juce::ScrollBar::thumbColourId);
    if (down) colour = colour.brighter(0.25f);
    else if (mouseOver) colour = colour.brighter(0.12f);
    g.setColour(colour);
    g.fillRoundedRectangle(thumb.reduced(2).toFloat(), 3.0f);
}

void AyotbiLook::fillTextEditorBackground(juce::Graphics& g, int width, int height, juce::TextEditor& editor)
{
    g.setColour(editor.findColour(juce::TextEditor::backgroundColourId).withMultipliedAlpha(editor.isEnabled() ? 1.0f : 0.5f));
    g.fillRoundedRectangle(juce::Rectangle<int>(width, height).toFloat(), 3.0f);
}

void AyotbiLook::drawTextEditorOutline(juce::Graphics& g, int width, int height, juce::TextEditor& editor)
{
    if (editor.isReadOnly() && !editor.hasKeyboardFocus(true)) return;

    const auto colour = editor.hasKeyboardFocus(true) ? editor.findColour(juce::TextEditor::focusedOutlineColourId)
                                                      : editor.findColour(juce::TextEditor::outlineColourId);
    g.setColour(colour);
    g.drawRoundedRectangle(juce::Rectangle<int>(width, height).toFloat().reduced(0.5f), 3.0f, 1.0f);
}

juce::Rectangle<int> AyotbiLook::getTooltipBounds(const juce::String& tip, juce::Point<int> screenPosition, juce::Rectangle<int> parentArea)
{
    juce::AttributedString string;
    string.append(tip, juce::Font(bodyFont()), workspaceColours::text);
    juce::TextLayout layout;
    layout.createLayout(string, 360.0f);
    const auto width = static_cast<int>(layout.getWidth()) + 16;
    const auto height = static_cast<int>(layout.getHeight()) + 10;
    return juce::Rectangle<int>(screenPosition.x > parentArea.getCentreX() ? screenPosition.x - (width + 12) : screenPosition.x + 12,
        screenPosition.y > parentArea.getCentreY() ? screenPosition.y - (height + 6) : screenPosition.y + 18, width, height)
        .constrainedWithin(parentArea);
}

void AyotbiLook::drawTooltip(juce::Graphics& g, const juce::String& tip, int width, int height)
{
    const auto bounds = juce::Rectangle<int>(width, height).toFloat();
    g.setColour(findColour(juce::TooltipWindow::backgroundColourId));
    g.fillRoundedRectangle(bounds, 3.0f);
    g.setColour(findColour(juce::TooltipWindow::outlineColourId));
    g.drawRoundedRectangle(bounds.reduced(0.5f), 3.0f, 1.0f);

    juce::AttributedString string;
    string.append(tip, juce::Font(bodyFont()), findColour(juce::TooltipWindow::textColourId));
    juce::TextLayout layout;
    layout.createLayout(string, static_cast<float>(width - 16));
    layout.draw(g, bounds.reduced(8.0f, 5.0f));
}

void TabLook::drawButtonBackground(juce::Graphics& g, juce::Button& button, const juce::Colour&, bool highlighted, bool)
{
    if (highlighted && !button.getToggleState()) {
        g.setColour(hoverFill.withAlpha(0.6f));
        g.fillRoundedRectangle(button.getLocalBounds().toFloat().reduced(1.0f), 3.0f);
    }
    if (button.getToggleState()) {
        g.setColour(accent);
        g.fillRect(button.getLocalBounds().removeFromBottom(2).reduced(6, 0));
    }
    if (button.hasKeyboardFocus(false)) {
        g.setColour(focusRing);
        g.drawRoundedRectangle(button.getLocalBounds().toFloat().reduced(1.0f), 3.0f, 1.0f);
    }
}

void TabLook::drawButtonText(juce::Graphics& g, juce::TextButton& button, bool highlighted, bool)
{
    const auto active = button.getToggleState();
    g.setColour(!button.isEnabled() ? disabled : active || highlighted ? workspaceColours::text : secondary);
    g.setFont(active ? strongFont(bodySize) : bodyFont());
    g.drawText(button.getButtonText(), button.getLocalBounds(), juce::Justification::centred, false);
}

}
