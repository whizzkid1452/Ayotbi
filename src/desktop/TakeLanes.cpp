#include "TakeLanes.h"
#include "WorkspaceColours.h"
#include "project/ClipLoop.h"
#include "project/TakeEdit.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace ayotbi::desktop {
namespace {

using namespace workspaceColours;

}

TakeLanes::TakeLanes(DesktopController& controller) : controller_(controller)
{
    formats_.registerBasicFormats();
    setTitle(juce::String::fromUTF8("테이크 레인"));
    setMouseCursor(juce::MouseCursor::CrosshairCursor);
}

TakeLanes::~TakeLanes()
{
    for (auto& entry : thumbnails_) entry.second->removeChangeListener(this);
}

void TakeLanes::setGroup(project::ProjectSnapshot source, project::Id id, std::vector<project::Id> order)
{
    if (source_.generation != source.generation || group_ != id) {
        for (auto& entry : thumbnails_) entry.second->removeChangeListener(this);
        thumbnails_.clear();
    }
    source_ = std::move(source);
    group_ = std::move(id);
    swipe_.reset();
    lanes_.clear();
    if (!group_.empty()) {
        const auto& model = *source_.project;
        const auto& group = model.takeGroups.at(group_);
        for (const auto& take : order)
            if (const auto span = project::takeRange(model, group, take)) lanes_.push_back({ take, *span });

        const auto first = std::ranges::min_element(lanes_, {}, [](const auto& lane) { return lane.time.begin; });
        const auto last = std::ranges::max_element(lanes_, {}, [](const auto& lane) { return lane.time.end; });
        if (first != lanes_.end()) {
            beginSeconds_ = project::secondsAtTicks(model, first->time.begin);
            endSeconds_ = project::secondsAtTicks(model, last->time.end);
        }
    }
    repaint();
}

void TakeLanes::selectTake(project::Id take)
{
    selected_ = std::move(take);
    repaint();
}

int TakeLanes::contentHeight() const
{
    return lanes_.empty() ? 91 : rulerHeight + static_cast<int>(lanes_.size()) * laneHeight;
}

double TakeLanes::scale() const
{
    return std::max(1, getWidth() - labelWidth - 1) / std::max(0.000001, endSeconds_ - beginSeconds_);
}

int TakeLanes::xAtSeconds(double seconds) const
{
    return labelWidth + static_cast<int>(std::lround((seconds - beginSeconds_) * scale()));
}

int TakeLanes::xAt(project::Ticks tick) const
{
    return xAtSeconds(project::secondsAtTicks(*source_.project, tick));
}

juce::Rectangle<int> TakeLanes::laneBounds(std::size_t index) const
{
    return { 0, rulerHeight + static_cast<int>(index) * laneHeight, getWidth(), laneHeight };
}

juce::AudioThumbnail& TakeLanes::thumbnail(const std::string& hash)
{
    auto& waveform = thumbnails_[hash];
    if (!waveform) {
        waveform = std::make_unique<juce::AudioThumbnail>(512, formats_, cache_);
        waveform->addChangeListener(this);
        waveform->setSource(new juce::FileInputSource(controller_.audioFile(hash)));
    }
    return *waveform;
}

void TakeLanes::paintAudio(juce::Graphics& g, juce::Rectangle<int> row, const project::AudioClip& take)
{
    const auto& model = *source_.project;
    const auto& asset = model.assets.at(take.assetHash);
    g.setColour(accent.withAlpha(0.72f));
    project::visitClipWindows(take.sourceLength, take.loop, [&](const project::ClipWindow<project::Samples>& window) {
        const auto start = project::audioClipSecondsAtSample(model, take, window.playback.value);
        const auto end = project::audioClipSecondsAtSample(model, take, window.playback.value + window.length.value);
        const auto first = xAtSeconds(start);
        const auto width = xAtSeconds(end) - first;
        if (width <= 0) return;

        const auto sourceStart = static_cast<double>(take.sourceOffset.value + window.source.value) / asset.sampleRateHz;
        const auto sourceEnd = sourceStart + static_cast<double>(window.length.value) / asset.sampleRateHz;
        thumbnail(take.assetHash).drawChannels(g, row.reduced(0, 6).withX(first).withWidth(width), sourceStart, sourceEnd, 1.0f);
    });
}

void TakeLanes::paintMidi(juce::Graphics& g, juce::Rectangle<int> row, const project::MidiClip& take) const
{
    const auto& notes = source_.project->patterns.at(take.patternId).notes;
    g.setColour(workspaceColours::noteFill);
    project::visitClipWindows(take.length, take.loop, [&](const project::ClipWindow<project::Ticks>& window) {
        const auto clipStart = take.position.value + window.playback.value;
        const auto firstNote = take.sourceOffset.value + window.source.value;
        const auto pastLastNote = firstNote + window.length.value;
        for (const auto& [id, note] : notes) {
            (void)id;
            const auto start = std::max(firstNote, note.position.value);
            const auto end = std::min(pastLastNote, note.position.value + note.length.value);
            if (end <= start) continue;

            const auto x = xAt({ clipStart + (start - firstNote) });
            const auto right = xAt({ clipStart + (end - firstNote) });
            const auto y = row.getBottom() - 5 - note.pitch * (row.getHeight() - 10) / 127;
            g.fillRect(x, y, std::max(1, right - x), 2);
        }
    });
}

void TakeLanes::paint(juce::Graphics& g)
{
    g.fillAll(background);
    g.setFont(juce::FontOptions(captionSize));
    if (lanes_.empty()) {
        g.setColour(secondary);
        g.drawText(juce::String::fromUTF8("테이크 그룹을 선택하면 레인을 편집할 수 있습니다."), getLocalBounds().reduced(12), juce::Justification::centredLeft);
        return;
    }

    const auto& model = *source_.project;
    const auto& group = model.takeGroups.at(group_);
    g.setColour(secondary);
    g.drawText(juce::String::fromUTF8("초"), 10, 0, labelWidth - 10, rulerHeight, juce::Justification::centredLeft);
    constexpr int rulerDivisions = 4;
    for (int index = 0; index <= rulerDivisions; ++index) {
        const auto time = std::lerp(beginSeconds_, endSeconds_, static_cast<double>(index) / rulerDivisions);
        const auto x = xAtSeconds(time);
        g.drawText(juce::String(time, 2), std::min(x + 3, getWidth() - 44), 0, 41, rulerHeight, juce::Justification::centredLeft);
        g.setColour(separator);
        g.drawVerticalLine(x, static_cast<float>(rulerHeight), static_cast<float>(getHeight()));
        g.setColour(secondary);
    }

    const auto visible = g.getClipBounds();
    for (std::size_t index = 0; index < lanes_.size(); ++index) {
        const auto row = laneBounds(index);
        if (!row.intersects(visible)) continue;

        const auto& lane = lanes_[index];
        g.setColour(lane.id == selected_ ? raised : surface);
        g.fillRect(row.withWidth(labelWidth));
        g.setColour(workspaceColours::text);
        g.drawText(juce::String::fromUTF8("테이크 ") + juce::String(index + 1), row.withWidth(labelWidth).reduced(8, 0), juce::Justification::centredLeft);
        const auto left = xAt(lane.time.begin);
        const auto width = std::max(1, xAt(lane.time.end) - left);
        g.setColour(raised.withAlpha(0.7f));
        g.fillRect(row.withX(left).withWidth(width).reduced(0, 2));
        if (const auto audio = group.audioTakes.find(lane.id); audio != group.audioTakes.end()) paintAudio(g, row, audio->second);
        else paintMidi(g, row, group.midiTakes.at(lane.id));

        const auto highlight = [&](auto begin, auto end, juce::Colour colour) {
            const auto x = xAt(begin);
            const auto length = std::max(1, xAt(end) - x);
            g.setColour(colour.withAlpha(0.25f));
            g.fillRect(row.withX(x).withWidth(length).reduced(0, 2));
            g.setColour(colour);
            g.fillRect(x, row.getY() + 2, length, 3);
        };
        for (const auto& section : group.sections)
            if (section.takeId == lane.id)
                highlight(section.wholeTake ? lane.time.begin : section.begin, section.wholeTake ? lane.time.end : section.end, accent);

        if (swipe_ && swipe_->lane == index)
            highlight(std::min(swipe_->anchor, swipe_->position), std::max(swipe_->anchor, swipe_->position), markerColour);
        g.setColour(separator);
        g.drawHorizontalLine(row.getBottom() - 1, 0.0f, static_cast<float>(getWidth()));
    }
}

project::Ticks TakeLanes::tickAt(int x, const Lane& lane) const
{
    const auto& model = *source_.project;
    const auto seconds = std::clamp(beginSeconds_ + (x - labelWidth) / scale(), beginSeconds_, endSeconds_);
    const auto time = project::ticksAtSeconds(model, seconds).value_or(lane.time.begin);
    return std::clamp(project::snapTimelineTicks(model, time, controller_.gridDivision(), scale()), lane.time.begin, lane.time.end);
}

void TakeLanes::mouseDown(const juce::MouseEvent& event)
{
    if (!event.mods.isLeftButtonDown() || event.y < rulerHeight) return;

    const auto row = static_cast<std::size_t>((event.y - rulerHeight) / laneHeight);
    if (row >= lanes_.size()) return;

    const auto& lane = lanes_[row];
    if (onSelect) onSelect(lane.id);
    if (event.x < xAt(lane.time.begin) || event.x > xAt(lane.time.end)) return;

    const auto at = tickAt(event.x, lane);
    swipe_ = Swipe { row, at, at };
}

void TakeLanes::mouseDrag(const juce::MouseEvent& event)
{
    if (!swipe_) return;

    swipe_->position = tickAt(event.x, lanes_[swipe_->lane]);
    repaint();
}

void TakeLanes::mouseUp(const juce::MouseEvent& event)
{
    if (!swipe_) return;

    const auto completed = *swipe_;
    swipe_.reset();
    const auto& lane = lanes_[completed.lane];
    const auto end = tickAt(event.x, lane);
    if (completed.anchor != end && onSwipe)
        onSwipe({ lane.id, std::min(completed.anchor, end), std::max(completed.anchor, end) });

    repaint();
}

}
