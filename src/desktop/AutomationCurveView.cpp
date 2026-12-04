#include "AutomationCurveView.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include "WorkspaceColours.h"

namespace ayotbi::desktop {
namespace {
constexpr float left = 62, top = 26, bottom = 26, right = 18;
constexpr double maximumTimelineSeconds = 86400.0;
}
AutomationCurveView::AutomationCurveView(DesktopController& controller, const ShortcutSettings& shortcuts)
    : controller_(controller), shortcuts_(shortcuts), source_(controller.snapshot())
{
    setSize(1000, 244); setWantsKeyboardFocus(true); setTitle(juce::String::fromUTF8("오토메이션 포인트 그래프"));
}
void AutomationCurveView::setLane(project::Id id)
{
    if (laneId_ != id) { laneId_ = std::move(id); selected_.clear(); gesture_.reset(); }
    synchronize();
}

void AutomationCurveView::setTimelineScale(double pixelsPerSecond)
{
    if (timelineScale_ == pixelsPerSecond) return;

    timelineScale_ = pixelsPerSecond;
    gesture_.reset();
    repaint();
}

float AutomationCurveView::endX() const
{
    return static_cast<float>(getWidth()) - (timelineScale_ > 0.0 ? 0.0f : right);
}
const project::AutomationLane* AutomationCurveView::lane() const
{
    const auto found = source_.project->automation.find(laneId_); return found == source_.project->automation.end() ? nullptr : &found->second;
}
void AutomationCurveView::synchronize()
{
    const auto current = controller_.snapshot();
    if (current.generation != source_.generation || current.revision != source_.revision) gesture_.reset();
    source_ = current; if (!lane() || !lane()->points.contains(selected_)) selected_.clear(); repaint();
}
std::pair<double, double> AutomationCurveView::range() const
{
    if (!lane() || lane()->target == project::AutomationTarget::trackGain) return { -60, 6 };
    return lane()->target == project::AutomationTarget::trackPan ? std::pair<double, double> { -1, 1 } : std::pair<double, double> { 0, 1 };
}
long double AutomationCurveView::duration() const
{
    long double result = static_cast<long double>(source_.project->ticksPerQuarter) * 16;
    if (lane()) for (const auto& [id, point] : lane()->points) { (void)id; result = std::max(result, static_cast<long double>(point.position.value) + source_.project->ticksPerQuarter * 2.0L); }
    return result;
}
juce::Point<float> AutomationCurveView::position(const project::AutomationPoint& point) const
{
    const auto [minimum, maximum] = range();
    const auto x = timelineScale_ > 0.0
        ? static_cast<float>(project::secondsAtTicks(*source_.project, point.position) * timelineScale_)
        : left + static_cast<float>(point.position.value / duration()) * (endX() - left);
    return { x,
        top + static_cast<float>((maximum - point.value) / (maximum - minimum)) * (getHeight() - top - bottom) };
}
std::optional<project::AutomationPoint> AutomationCurveView::pointAt(juce::Point<float> location) const
{
    if (!lane()) return {};
    project::Ticks ticks;
    if (timelineScale_ > 0.0) {
        const auto seconds = juce::jlimit(0.0, maximumTimelineSeconds, static_cast<double>(location.x) / timelineScale_);
        const auto unsnapped = project::ticksAtSeconds(*source_.project, seconds);
        if (!unsnapped) return {};

        ticks = project::snapTimelineTicks(*source_.project, *unsnapped, controller_.gridDivision(), timelineScale_);
    } else {
        const auto ratio = juce::jlimit(0.0L, 1.0L, static_cast<long double>((location.x - left) / (endX() - left)));
        const int grid = std::max(1, source_.project->ticksPerQuarter / 4);
        const auto rounded = std::round(ratio * duration() / grid) * grid;
        if (rounded > std::numeric_limits<std::int64_t>::max()) return {};

        ticks = { static_cast<std::int64_t>(rounded) };
    }

    const auto [minimum, maximum] = range();
    const auto value = maximum - juce::jlimit(0.0, 1.0, static_cast<double>((location.y - top) / (getHeight() - top - bottom))) * (maximum - minimum);
    return project::AutomationPoint { ticks, std::round(value * 1000) / 1000 };
}
juce::Rectangle<float> AutomationCurveView::pointBounds(const project::Id& id) const
{
    if (!lane() || !lane()->points.contains(id)) return {};
    const auto point = gesture_ && gesture_->point == id ? gesture_->preview : lane()->points.at(id);
    const auto centre = position(point); return { centre.x - 6, centre.y - 6, 12, 12 };
}
void AutomationCurveView::paint(juce::Graphics& g)
{
    const bool followsTimeline = timelineScale_ > 0.0;
    const float startX = followsTimeline ? 0.0f : left;
    if (!followsTimeline) g.fillAll(workspaceColours::background);
    const auto [minimum, maximum] = range();
    g.setFont(workspaceColours::captionFont());
    for (int row = 0; row <= 4; ++row) {
        const float y = top + (getHeight() - top - bottom) * static_cast<float>(row) / 4;
        g.setColour(workspaceColours::separator);
        g.drawHorizontalLine(static_cast<int>(y), startX, endX());
        if (!followsTimeline) {
            g.setColour(workspaceColours::secondary);
            g.drawText(juce::String(maximum - (maximum - minimum) * row / 4, 2),
                0, static_cast<int>(y) - 8, 54, 16, juce::Justification::centredRight);
        }
    }
    for (int column = 0; !followsTimeline && column <= 8; ++column) {
        const float x = left + (getWidth() - left - right) * static_cast<float>(column) / 8;
        g.setColour(workspaceColours::separator); g.drawVerticalLine(static_cast<int>(x), top, static_cast<float>(getHeight()) - bottom);
        g.setColour(workspaceColours::secondary); g.drawText(juce::String(static_cast<double>(duration() * column / 8 / source_.project->ticksPerQuarter + 1), 1), static_cast<int>(x) - 22, 3, 44, 18, juce::Justification::centred);
    }
    const auto* selectedLane = lane();
    if (!selectedLane || selectedLane->points.empty()) {
        const auto* help = "대상을 고르고 레인을 만드세요.";
        if (selectedLane)
            help = isEnabled() ? "빈 곳을 두 번 클릭해 포인트를 추가하세요." : "이 레인에는 아직 포인트가 없습니다.";

        g.setColour(workspaceColours::secondary);
        g.drawFittedText(juce::String::fromUTF8(help), getLocalBounds().reduced(12), juce::Justification::centred, 2);
        return;
    }

    auto points = selectedLane->points;
    if (gesture_) points.at(gesture_->point) = gesture_->preview;
    std::vector<project::AutomationPoint> ordered; for (const auto& [id, point] : points) { (void)id; ordered.push_back(point); }
    std::sort(ordered.begin(), ordered.end(), [](const auto& a, const auto& b) { return a.position < b.position; });
    juce::Path curve; curve.startNewSubPath(startX, position(ordered.front()).y); curve.lineTo(position(ordered.front()));
    for (std::size_t index = 1; index < ordered.size(); ++index) {
        const auto& a = ordered[index - 1]; const auto& b = ordered[index];
        if (lane()->target != project::AutomationTarget::trackGain) { curve.lineTo(position(b)); continue; }
        const auto start = position(a), end = position(b);
        const float va = tracktion::engine::decibelsToVolumeFaderPosition(static_cast<float>(a.value));
        const float vb = tracktion::engine::decibelsToVolumeFaderPosition(static_cast<float>(b.value));
        for (int step = 1; step <= 32; ++step) {
            const float fraction = static_cast<float>(step) / 32;
            const double value = tracktion::engine::volumeFaderPositionToDB(va + (vb - va) * fraction);
            const float y = top + static_cast<float>((maximum - value) / (maximum - minimum)) * (getHeight() - top - bottom);
            curve.lineTo(start.x + (end.x - start.x) * fraction, y);
        }
    }
    curve.lineTo(endX(), position(ordered.back()).y);
    g.setColour(workspaceColours::noteFill); g.strokePath(curve, juce::PathStrokeType(2));
    for (const auto& [id, point] : points) { (void)point; g.setColour(juce::Colour(id == selected_ ? 0xfff1c979 : 0xff7ce0d4)); g.fillEllipse(pointBounds(id)); }
}
void AutomationCurveView::select(project::Id id) { selected_ = std::move(id); repaint(); if (onSelection) onSelection(); }
void AutomationCurveView::selectPoint(project::Id id) { if (lane() && lane()->points.contains(id)) select(std::move(id)); }
void AutomationCurveView::mouseDown(const juce::MouseEvent& event)
{
    if (controller_.busy() || controller_.inputActive() || !lane()) return;
    synchronize();
    if (!lane()) return;
    for (const auto& [id, point] : lane()->points) if (pointBounds(id).expanded(4).contains(event.position)) {
        select(id); gesture_ = Gesture { source_, id, point }; return;
    }
    select({});
}
void AutomationCurveView::mouseDrag(const juce::MouseEvent& event)
{
    if (!gesture_) return;
    const auto current = controller_.snapshot();
    if (current.generation != gesture_->source.generation || current.revision != gesture_->source.revision || controller_.busy() || controller_.inputActive()) { gesture_.reset(); repaint(); return; }
    if (const auto point = pointAt(event.position)) gesture_->preview = *point;
    repaint();
}
void AutomationCurveView::mouseUp(const juce::MouseEvent&)
{
    if (!gesture_) return; auto gesture = std::move(*gesture_); gesture_.reset();
    controller_.editAutomation(project::PutAutomationPoint { laneId_, gesture.point, gesture.preview }, gesture.source); synchronize(); if (onSelection) onSelection();
}
void AutomationCurveView::mouseDoubleClick(const juce::MouseEvent& event)
{
    if (controller_.busy() || controller_.inputActive() || !lane()) return;
    const auto point = pointAt(event.position); if (!point) return;
    const auto id = juce::Uuid().toString().toStdString();
    if (controller_.editAutomation(project::PutAutomationPoint { laneId_, id, *point, project::PutMode::create }, source_)) { synchronize(); select(id); }
}
bool AutomationCurveView::keyPressed(const juce::KeyPress& key)
{
    if (key.getKeyCode() == juce::KeyPress::escapeKey && gesture_) { gesture_.reset(); repaint(); return true; }
    if (shortcuts_.actionFor(key, ShortcutContext::automation) == ShortcutAction::deleteSelection && !selected_.empty()) {
        controller_.editAutomation(project::EraseAutomationPoints { laneId_, { selected_ } }, source_); synchronize(); if (onSelection) onSelection(); return true;
    }
    return false;
}
}
