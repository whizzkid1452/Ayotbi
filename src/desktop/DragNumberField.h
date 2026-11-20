#pragma once

#include "WorkspaceColours.h"

namespace ayotbi::desktop {

// A numeric field edited by dragging up and down, by the arrow keys, or by typing after a double click.
// Dragging reports intermediate values through onDrag and the final value through onCommit when the mouse is released.
class DragNumberField final : public juce::Component, public juce::SettableTooltipClient, private juce::TextEditor::Listener {
public:
    explicit DragNumberField(const juce::String& name)
    {
        setTitle(name);
        setWantsKeyboardFocus(true);
        setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
        format = [](double value) { return juce::String(value, 2); };
        parse = [](const juce::String& input) -> std::optional<double> {
            const auto trimmed = input.trim();
            if (trimmed.isEmpty() || !trimmed.containsOnly("-0123456789.")) return {};
            return trimmed.getDoubleValue();
        };
        addChildComponent(editor_);
        editor_.addListener(this);
        editor_.setJustification(juce::Justification::centred);
        editor_.setFont(juce::Font(workspaceColours::numericFont(workspaceColours::labelSize, juce::Font::bold)));
    }

    std::function<juce::String(double)> format;
    std::function<std::optional<double>(const juce::String&)> parse;
    std::function<void(double)> onDrag, onCommit;
    std::function<void()> onDragCancel;
    double valuePerPixel = 1.0, fineValuePerPixel = 0.01, keyStep = 1.0;
    bool draggable = true;

    void setRange(double minimum, double maximum) { minimum_ = minimum; maximum_ = maximum; }

    void setValue(double value)
    {
        if (dragging_) return;
        const auto next = juce::jlimit(minimum_, maximum_, value);
        if (juce::exactlyEqual(next, value_)) return;
        value_ = next;
        repaint();
    }

    [[nodiscard]] double value() const { return value_; }
    [[nodiscard]] bool editing() const { return dragging_ || editor_.isVisible(); }

    void beginTextEdit()
    {
        if (!isEnabled()) return;
        editor_.setBounds(getLocalBounds());
        editor_.setText(format(value_), false);
        editor_.setVisible(true);
        editor_.grabKeyboardFocus();
        editor_.selectAll();
    }

    void paint(juce::Graphics& g) override
    {
        using namespace workspaceColours;
        const auto area = getLocalBounds().toFloat().reduced(0.5f);
        g.setColour(dragging_ ? hoverFill : raised);
        g.fillRoundedRectangle(area, 3.0f);
        if (hasKeyboardFocus(false) || isMouseOver(true)) {
            g.setColour(hasKeyboardFocus(false) ? focusRing : separator.brighter(0.25f));
            g.drawRoundedRectangle(area, 3.0f, 1.0f);
        }
        if (editor_.isVisible()) return;
        g.setColour(!isEnabled() ? disabled : dragging_ ? accent : workspaceColours::text);
        g.setFont(numericFont(labelSize, juce::Font::bold));
        g.drawText(format(value_), getLocalBounds().reduced(4, 0), juce::Justification::centred, false);
    }

    void resized() override { editor_.setBounds(getLocalBounds()); }
    void mouseEnter(const juce::MouseEvent&) override { repaint(); }
    void mouseExit(const juce::MouseEvent&) override { repaint(); }
    void focusGained(FocusChangeType) override { repaint(); }
    void focusLost(FocusChangeType) override { repaint(); }

    void mouseDown(const juce::MouseEvent&) override
    {
        if (!isEnabled() || !draggable) return;
        dragStart_ = value_;
        moved_ = false;
        grabKeyboardFocus();
    }

    void mouseDrag(const juce::MouseEvent& event) override
    {
        if (!isEnabled() || !draggable) return;
        const auto distance = -event.getDistanceFromDragStartY();
        if (!moved_ && std::abs(distance) < 2) return;
        moved_ = true;
        dragging_ = true;
        const auto step = event.mods.isShiftDown() ? fineValuePerPixel : valuePerPixel;
        value_ = juce::jlimit(minimum_, maximum_, dragStart_ + distance * step);
        if (onDrag) onDrag(value_);
        repaint();
    }

    void mouseUp(const juce::MouseEvent&) override
    {
        if (!dragging_) return;
        dragging_ = false;
        repaint();
        if (moved_ && onCommit) onCommit(value_);
    }

    void mouseDoubleClick(const juce::MouseEvent&) override { beginTextEdit(); }

    bool keyPressed(const juce::KeyPress& key) override
    {
        if (!isEnabled()) return false;
        if (key == juce::KeyPress::returnKey) { beginTextEdit(); return true; }
        const auto direction = key == juce::KeyPress::upKey ? 1.0 : key == juce::KeyPress::downKey ? -1.0 : 0.0;
        if (direction == 0.0 || !draggable) return false;
        const auto step = key.getModifiers().isShiftDown() ? fineValuePerPixel : keyStep;
        value_ = juce::jlimit(minimum_, maximum_, value_ + direction * step);
        repaint();
        if (onCommit) onCommit(value_);
        return true;
    }

private:
    void textEditorReturnKeyPressed(juce::TextEditor&) override
    {
        const auto parsed = parse(editor_.getText());
        editor_.setVisible(false);
        grabKeyboardFocus();
        if (!parsed) { repaint(); return; }
        value_ = juce::jlimit(minimum_, maximum_, *parsed);
        repaint();
        if (onCommit) onCommit(value_);
    }

    void textEditorEscapeKeyPressed(juce::TextEditor&) override
    {
        editor_.setVisible(false);
        grabKeyboardFocus();
        repaint();
    }

    void textEditorFocusLost(juce::TextEditor&) override
    {
        editor_.setVisible(false);
        repaint();
    }

    juce::TextEditor editor_;
    double value_ = 0, minimum_ = -1.0e9, maximum_ = 1.0e9, dragStart_ = 0;
    bool dragging_ = false, moved_ = false;
};

}
