#pragma once
#include "DesktopController.h"
#include "ShortcutSettings.h"

namespace ayotbi::desktop {
class AutomationCurveView final : public juce::Component {
public:
    explicit AutomationCurveView(DesktopController&, const ShortcutSettings& = ShortcutSettings::defaults());
    void setLane(project::Id);
    void setTimelineScale(double pixelsPerSecond);
    void synchronize();
    void selectPoint(project::Id);
    [[nodiscard]] const project::Id& selectedPoint() const { return selected_; }
    [[nodiscard]] juce::Rectangle<float> pointBounds(const project::Id&) const;
    void paint(juce::Graphics&) override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseDoubleClick(const juce::MouseEvent&) override;
    bool keyPressed(const juce::KeyPress&) override;
    std::function<void()> onSelection;
private:
    struct Gesture { project::ProjectSnapshot source; project::Id point; project::AutomationPoint preview; };
    [[nodiscard]] const project::AutomationLane* lane() const;
    [[nodiscard]] std::pair<double, double> range() const;
    [[nodiscard]] long double duration() const;
    [[nodiscard]] juce::Point<float> position(const project::AutomationPoint&) const;
    [[nodiscard]] float endX() const;
    [[nodiscard]] std::optional<project::AutomationPoint> pointAt(juce::Point<float>) const;
    void select(project::Id);
    DesktopController& controller_;
    const ShortcutSettings& shortcuts_;
    project::ProjectSnapshot source_;
    project::Id laneId_, selected_;
    std::optional<Gesture> gesture_;
    double timelineScale_ = 0;
};
}
