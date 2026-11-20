#pragma once

#include "WorkspaceColours.h"

namespace ayotbi::desktop {

class TransportButton final : public juce::Button {
public:
    enum class Icon { rewind, play, stop, record, metronome };

    explicit TransportButton(Icon icon) : Button(juce::String {}), icon_(icon) {}

    // Called for right clicks instead of toggling the button.
    std::function<void()> onPopupMenu;

    void mouseDown(const juce::MouseEvent& event) override
    {
        if (event.mods.isPopupMenu() && onPopupMenu) { onPopupMenu(); return; }
        Button::mouseDown(event);
    }

    void mouseUp(const juce::MouseEvent& event) override
    {
        if (event.mods.isPopupMenu() && onPopupMenu) return;
        Button::mouseUp(event);
    }

    void paintButton(juce::Graphics& g, bool highlighted, bool down) override
    {
        using namespace workspaceColours;

        const bool active = getToggleState();
        const auto fill = active ? (icon_ == Icon::record ? recordColour : accent) : raised;
        const auto area = getLocalBounds().toFloat().reduced(1);
        g.setColour(fill.brighter(down ? 0.18f : highlighted ? 0.07f : 0.0f));
        g.fillRoundedRectangle(area, 4);
        if (hasKeyboardFocus(false)) {
            g.setColour(accent);
            g.drawRoundedRectangle(area, 4, 1);
        }

        auto colour = active ? accentText : icon_ == Icon::record ? recordColour : workspaceColours::text;
        if (!isEnabled()) colour = colour.withAlpha(0.45f);
        g.setColour(colour);
        const auto x = area.getCentreX(), y = area.getCentreY();
        juce::Path shape;
        switch (icon_) {
            case Icon::rewind:
                g.fillRect(x - 6, y - 6, 2.0f, 12.0f);
                shape.addTriangle(x - 3, y, x + 6, y - 6, x + 6, y + 6);
                g.fillPath(shape);
                break;
            case Icon::play:
                if (active) {
                    g.fillRect(x - 5, y - 6, 3.0f, 12.0f);
                    g.fillRect(x + 2, y - 6, 3.0f, 12.0f);
                } else {
                    shape.addTriangle(x - 5, y - 6, x - 5, y + 6, x + 6, y);
                    g.fillPath(shape);
                }
                break;
            case Icon::stop:
                g.fillRect(x - 5, y - 5, 10.0f, 10.0f);
                break;
            case Icon::record:
                g.fillEllipse(x - 5.5f, y - 5.5f, 11.0f, 11.0f);
                break;
            case Icon::metronome:
                shape.startNewSubPath(x - 7, y + 6);
                shape.lineTo(x - 3, y - 6);
                shape.lineTo(x + 2, y - 6);
                shape.lineTo(x + 7, y + 6);
                shape.closeSubPath();
                shape.startNewSubPath(x, y + 3);
                shape.lineTo(x + 6, y - 7);
                g.strokePath(shape, juce::PathStrokeType(1.4f));
                break;
        }
    }

private:
    Icon icon_;
};

}
