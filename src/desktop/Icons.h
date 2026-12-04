#pragma once

#include "WorkspaceColours.h"

namespace ayotbi::desktop {

enum class Icon {
    browser, sourceControl, reviews, branch, check, refresh, more, sync, publish, close, chevronDown, chevronRight,
    plus, discard, openFile, fetch, pull, push, target, filter, arrowDown, arrowUp, clip, device, mixer, automation, sparkle
};

// Stroked line icons drawn on a 16 x 16 grid and scaled into the target area.
[[nodiscard]] inline juce::Path iconPath(Icon icon)
{
    juce::Path p;
    const auto circle = [&p](float x, float y, float r) { p.addEllipse(x - r, y - r, r * 2, r * 2); };
    switch (icon) {
        case Icon::browser:
            p.addRoundedRectangle(2.5f, 3.0f, 11.0f, 10.0f, 1.5f);
            p.startNewSubPath(2.5f, 6.0f); p.lineTo(13.5f, 6.0f);
            p.startNewSubPath(5.0f, 8.5f); p.lineTo(11.0f, 8.5f);
            p.startNewSubPath(5.0f, 10.8f); p.lineTo(9.0f, 10.8f);
            break;
        case Icon::sourceControl:
        case Icon::branch:
            circle(4.5f, 3.5f, 1.6f); circle(4.5f, 12.5f, 1.6f); circle(11.5f, 4.5f, 1.6f);
            p.startNewSubPath(4.5f, 5.1f); p.lineTo(4.5f, 10.9f);
            p.startNewSubPath(11.5f, 6.1f); p.cubicTo(11.5f, 9.0f, 6.0f, 8.5f, 4.8f, 10.9f);
            break;
        case Icon::reviews:
            p.startNewSubPath(2.5f, 3.5f); p.lineTo(13.5f, 3.5f); p.lineTo(13.5f, 10.5f); p.lineTo(7.5f, 10.5f);
            p.lineTo(4.5f, 13.0f); p.lineTo(4.5f, 10.5f); p.lineTo(2.5f, 10.5f); p.closeSubPath();
            p.startNewSubPath(5.0f, 6.0f); p.lineTo(11.0f, 6.0f);
            p.startNewSubPath(5.0f, 8.2f); p.lineTo(9.0f, 8.2f);
            break;
        case Icon::check:
            p.startNewSubPath(3.0f, 8.5f); p.lineTo(6.5f, 12.0f); p.lineTo(13.0f, 4.5f);
            break;
        case Icon::sparkle:
            p.startNewSubPath(7.0f, 2.5f); p.quadraticTo(7.0f, 7.0f, 12.0f, 8.0f);
            p.quadraticTo(7.0f, 9.0f, 7.0f, 13.5f); p.quadraticTo(7.0f, 9.0f, 2.0f, 8.0f);
            p.quadraticTo(7.0f, 7.0f, 7.0f, 2.5f); p.closeSubPath();
            p.startNewSubPath(12.5f, 2.0f); p.lineTo(12.5f, 5.5f);
            p.startNewSubPath(10.75f, 3.75f); p.lineTo(14.25f, 3.75f);
            break;
        case Icon::refresh:
            p.addCentredArc(8.0f, 8.0f, 5.0f, 5.0f, 0.0f, 0.6f, 5.6f, true);
            p.startNewSubPath(10.0f, 1.8f); p.lineTo(11.0f, 4.2f); p.lineTo(8.5f, 5.0f);
            break;
        case Icon::more:
            circle(3.5f, 8.0f, 0.9f); circle(8.0f, 8.0f, 0.9f); circle(12.5f, 8.0f, 0.9f);
            break;
        case Icon::sync:
            p.addCentredArc(8.0f, 8.0f, 5.0f, 5.0f, 0.0f, 0.4f, 2.8f, true);
            p.startNewSubPath(12.6f, 9.6f); p.lineTo(12.8f, 12.2f); p.lineTo(10.4f, 11.2f);
            p.addCentredArc(8.0f, 8.0f, 5.0f, 5.0f, 0.0f, 3.5f, 5.9f, true);
            p.startNewSubPath(3.4f, 6.4f); p.lineTo(3.2f, 3.8f); p.lineTo(5.6f, 4.8f);
            break;
        case Icon::publish:
            p.startNewSubPath(4.5f, 12.5f); p.cubicTo(1.5f, 12.5f, 1.5f, 7.5f, 4.8f, 7.6f);
            p.cubicTo(5.2f, 3.5f, 11.2f, 3.5f, 11.6f, 7.2f); p.cubicTo(14.8f, 7.4f, 14.6f, 12.5f, 11.5f, 12.5f);
            p.startNewSubPath(8.0f, 13.5f); p.lineTo(8.0f, 8.5f);
            p.startNewSubPath(6.2f, 10.2f); p.lineTo(8.0f, 8.4f); p.lineTo(9.8f, 10.2f);
            break;
        case Icon::close:
            p.startNewSubPath(4.0f, 4.0f); p.lineTo(12.0f, 12.0f);
            p.startNewSubPath(12.0f, 4.0f); p.lineTo(4.0f, 12.0f);
            break;
        case Icon::chevronDown:
            p.startNewSubPath(4.0f, 6.0f); p.lineTo(8.0f, 10.0f); p.lineTo(12.0f, 6.0f);
            break;
        case Icon::chevronRight:
            p.startNewSubPath(6.0f, 4.0f); p.lineTo(10.0f, 8.0f); p.lineTo(6.0f, 12.0f);
            break;
        case Icon::plus:
            p.startNewSubPath(8.0f, 3.0f); p.lineTo(8.0f, 13.0f);
            p.startNewSubPath(3.0f, 8.0f); p.lineTo(13.0f, 8.0f);
            break;
        case Icon::discard:
            p.startNewSubPath(5.5f, 3.5f); p.lineTo(3.0f, 6.0f); p.lineTo(5.5f, 8.5f);
            p.startNewSubPath(3.0f, 6.0f); p.lineTo(9.5f, 6.0f); p.cubicTo(14.0f, 6.0f, 14.0f, 12.5f, 9.5f, 12.5f); p.lineTo(5.0f, 12.5f);
            break;
        case Icon::openFile:
            p.startNewSubPath(9.0f, 2.5f); p.lineTo(3.5f, 2.5f); p.lineTo(3.5f, 13.5f); p.lineTo(12.5f, 13.5f); p.lineTo(12.5f, 6.0f); p.closeSubPath();
            p.startNewSubPath(9.0f, 2.5f); p.lineTo(9.0f, 6.0f); p.lineTo(12.5f, 6.0f);
            break;
        case Icon::fetch:
            p.startNewSubPath(4.5f, 11.5f); p.cubicTo(1.5f, 11.5f, 1.5f, 6.5f, 4.8f, 6.6f);
            p.cubicTo(5.2f, 2.5f, 11.2f, 2.5f, 11.6f, 6.2f); p.cubicTo(14.8f, 6.4f, 14.6f, 11.5f, 11.5f, 11.5f);
            p.startNewSubPath(8.0f, 7.5f); p.lineTo(8.0f, 13.5f);
            p.startNewSubPath(6.2f, 11.8f); p.lineTo(8.0f, 13.6f); p.lineTo(9.8f, 11.8f);
            break;
        case Icon::pull:
        case Icon::arrowDown:
            p.startNewSubPath(8.0f, 2.5f); p.lineTo(8.0f, 13.0f);
            p.startNewSubPath(4.0f, 9.0f); p.lineTo(8.0f, 13.0f); p.lineTo(12.0f, 9.0f);
            break;
        case Icon::push:
        case Icon::arrowUp:
            p.startNewSubPath(8.0f, 13.5f); p.lineTo(8.0f, 3.0f);
            p.startNewSubPath(4.0f, 7.0f); p.lineTo(8.0f, 3.0f); p.lineTo(12.0f, 7.0f);
            break;
        case Icon::target:
            circle(8.0f, 8.0f, 5.0f); circle(8.0f, 8.0f, 1.6f);
            break;
        case Icon::filter:
            p.startNewSubPath(2.5f, 3.5f); p.lineTo(13.5f, 3.5f); p.lineTo(9.2f, 8.5f); p.lineTo(9.2f, 13.0f);
            p.lineTo(6.8f, 11.8f); p.lineTo(6.8f, 8.5f); p.closeSubPath();
            break;
        case Icon::clip:
            p.addRoundedRectangle(2.0f, 4.5f, 12.0f, 7.0f, 1.2f);
            p.startNewSubPath(4.0f, 8.0f); p.lineTo(5.5f, 6.5f); p.lineTo(7.0f, 9.5f); p.lineTo(8.5f, 6.0f); p.lineTo(10.0f, 9.0f); p.lineTo(12.0f, 8.0f);
            break;
        case Icon::device:
            p.addRoundedRectangle(2.5f, 3.0f, 11.0f, 10.0f, 1.5f);
            circle(6.0f, 8.0f, 1.8f); circle(10.5f, 8.0f, 1.8f);
            break;
        case Icon::mixer:
            p.startNewSubPath(4.0f, 2.5f); p.lineTo(4.0f, 13.5f);
            p.startNewSubPath(8.0f, 2.5f); p.lineTo(8.0f, 13.5f);
            p.startNewSubPath(12.0f, 2.5f); p.lineTo(12.0f, 13.5f);
            p.addRectangle(2.5f, 9.0f, 3.0f, 2.0f); p.addRectangle(6.5f, 5.0f, 3.0f, 2.0f); p.addRectangle(10.5f, 8.0f, 3.0f, 2.0f);
            break;
        case Icon::automation:
            p.startNewSubPath(2.0f, 12.0f); p.lineTo(6.0f, 6.0f); p.lineTo(10.0f, 9.0f); p.lineTo(14.0f, 3.5f);
            circle(6.0f, 6.0f, 1.2f); circle(10.0f, 9.0f, 1.2f);
            break;
    }
    return p;
}

inline void drawIcon(juce::Graphics& g, Icon icon, juce::Rectangle<float> area, juce::Colour colour, float thickness = 1.3f)
{
    auto path = iconPath(icon);
    const auto side = juce::jmin(area.getWidth(), area.getHeight());
    const auto square = area.withSizeKeepingCentre(side, side);
    path.applyTransform(juce::AffineTransform::scale(side / 16.0f).translated(square.getX(), square.getY()));
    g.setColour(colour);
    g.strokePath(path, juce::PathStrokeType(thickness * side / 16.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

// A flat icon-only button with an optional label shown to screen readers and as a tooltip.
class IconButton final : public juce::Button {
public:
    IconButton(Icon icon, const juce::String& name) : Button(name), icon_(icon)
    {
        setTitle(name);
        setTooltip(name);
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void setIcon(Icon icon) { icon_ = icon; repaint(); }

    void paintButton(juce::Graphics& g, bool highlighted, bool down) override
    {
        using namespace workspaceColours;
        const auto area = getLocalBounds().toFloat();
        if (isEnabled() && (highlighted || down || getToggleState())) {
            g.setColour(down ? hoverFill.brighter(0.1f) : hoverFill);
            g.fillRoundedRectangle(area.reduced(1.0f), 4.0f);
        }
        if (hasKeyboardFocus(false)) {
            g.setColour(focusRing);
            g.drawRoundedRectangle(area.reduced(1.0f), 4.0f, 1.0f);
        }
        const auto colour = !isEnabled() ? disabled : getToggleState() || highlighted ? workspaceColours::text : secondary;
        const auto side = juce::jmin(16.0f, area.getHeight() - 6.0f, area.getWidth() - 6.0f);
        drawIcon(g, icon_, area.withSizeKeepingCentre(side, side), colour);
    }

private:
    Icon icon_;
};

}
