#include "Timeline.h"
#include "AyotbiLook.h"
#include "TrackColour.h"
#include "WorkspaceColours.h"

#include <algorithm>
#include <iterator>
#include <limits>
#include <type_traits>

namespace ayotbi::desktop {
namespace {

using namespace workspaceColours;

constexpr int trackInsertionEdge = 4;

template <typename Visit>
decltype(auto) visitStoredClip(const project::Project& project, const project::Id& id, Visit&& visit)
{
    if (const auto found = project.audioClips.find(id); found != project.audioClips.end()) return visit(found->second);
    return visit(project.midiClips.at(id));
}

}

bool Timeline::canDropClips() const
{
    return !controller_.inputActive() && !controller_.automationRecording() && !controller_.editingLocked();
}

Timeline::ClipDrop Timeline::previewMove(const Gesture& gesture, juce::Point<float> point, bool copy) const
{
    ClipDrop drop;
    drop.copy = copy;
    const auto reject = [&](const char* reason) {
        drop.error = juce::String::fromUTF8(reason);
        return std::move(drop);
    };

    const auto pixel = point.toInt();
    const auto* viewport = findParentComponentOfClass<juce::Viewport>();
    if (!getLocalBounds().contains(pixel) || (viewport && !viewport->getViewArea().contains(pixel))
        || pixel.x < headerWidth || pixel.y < rulerHeight())
        return reject("편곡 트랙 영역에 리전을 놓아주세요.");
    if (!canDropClips()) return reject("현재 프로젝트는 리전을 편집할 수 없습니다.");
    if (automationTrack_) {
        const auto top = rowTop(*automationTrack_) + rowHeight(*automationTrack_);
        if (pixel.y >= top && pixel.y < top + automationHeight)
            return reject("오토메이션 레인에는 리전을 놓을 수 없습니다.");
    }

    const auto& project = *gesture.source.project;
    const auto row = trackRowAt(pixel.y);
    const auto anchorRow = std::visit([&](const auto& clip) { return rowFor(clip.trackId); }, gesture.original);
    if (!anchorRow) return reject("선택한 리전의 트랙이 보이지 않습니다.");

    if (!row) {
        drop.targetRow = rows_.size();
        drop.insertion = project::ClipTrackInsertion {};
    } else {
        drop.targetRow = *row;
        const auto start = rowTop(*row);
        const auto end = start + rowHeight(*row);
        const auto boundary = pixel.y - start < trackInsertionEdge ? *row
            : end - pixel.y <= trackInsertionEdge ? *row + 1 : rows_.size();
        if (boundary > 0 && boundary < rows_.size() && !rows_[boundary - 1].folder && !rows_[boundary].folder
            && rowTop(boundary - 1) + rowHeight(boundary - 1) == rowTop(boundary)) {
            const auto& before = project.tracks.at(rows_[boundary].id);
            const auto& after = project.tracks.at(rows_[boundary - 1].id);
            if (before.folderId == after.folderId && before.kind != project::TrackKind::bus && after.kind != project::TrackKind::bus) {
                drop.insertion = project::ClipTrackInsertion { rows_[boundary].id, before.folderId };
                drop.targetRow = boundary;
            }
        }
        if (!drop.insertion && (rows_[*row].folder || project.tracks.at(rows_[*row].id).kind == project::TrackKind::bus))
            return reject("폴더와 버스 트랙에는 리전을 놓을 수 없습니다.");
    }
    if (drop.insertion && gesture.keepTrack) return reject("연결 편집 중인 리전은 원래 트랙에서만 움직일 수 있습니다.");

    const auto anchor = std::visit([](const auto& clip) { return clip.position; }, gesture.original);
    const auto delta = (point.x - gesture.origin.x) / zoom();
    const auto target = project::ticksAtSeconds(project,
        std::clamp(project::secondsAtTicks(project, anchor) + delta, 0.0, 86400.0));
    if (!target) return reject("사용할 수 없는 타임라인 위치입니다.");

    const auto vertical = !drop.insertion && !gesture.keepTrack
        ? static_cast<std::ptrdiff_t>(drop.targetRow) - static_cast<std::ptrdiff_t>(*anchorRow) : 0;
    auto horizontal = delta == 0.0 ? std::int64_t {}
        : project::snapTimelineTicks(project, *target, gesture.gridDivision, zoom()).value - anchor.value;
    std::set<project::Id> sources;
    for (const auto& id : gesture.moving) {
        const auto addPlacement = [&](const auto& clip) {
            const auto& origin = project.tracks.at(clip.trackId);
            if (origin.frozen) return juce::String::fromUTF8("동결된 트랙의 리전은 배치할 수 없습니다.");

            auto destination = clip.trackId;
            if (vertical != 0) {
                const auto from = rowFor(clip.trackId);
                const auto index = from ? static_cast<std::ptrdiff_t>(*from) + vertical : -1;
                if (index < 0 || static_cast<std::size_t>(index) >= rows_.size())
                    return juce::String::fromUTF8("선택한 리전 전체를 놓을 수 있는 트랙이 필요합니다.");

                const auto& targetRow = rows_[static_cast<std::size_t>(index)];
                if (targetRow.folder || project.tracks.at(targetRow.id).kind != origin.kind)
                    return juce::String::fromUTF8("같은 종류의 트랙에 리전을 놓아주세요.");
                if (project.tracks.at(targetRow.id).frozen)
                    return juce::String::fromUTF8("동결된 트랙에는 리전을 놓을 수 없습니다.");

                destination = targetRow.id;
            }

            horizontal = std::max(horizontal, -clip.position.value);
            auto maximum = std::numeric_limits<std::int64_t>::max() - clip.position.value;
            if constexpr (std::is_same_v<std::decay_t<decltype(clip)>, project::MidiClip>)
                maximum -= clip.playbackLength().value;
            horizontal = std::min(horizontal, maximum);
            drop.moves.push_back({ id, std::move(destination), clip.position });
            if (drop.insertion) sources.insert(clip.trackId);
            return juce::String {};
        };
        const auto error = visitStoredClip(project, id, addPlacement);
        if (error.isNotEmpty()) {
            drop.error = error;
            return drop;
        }
    }

    for (auto& move : drop.moves) move.position.value += horizontal;
    drop.start = { anchor.value + horizontal };
    std::ranges::copy_if(project.trackOrder, std::back_inserter(drop.newTracks), [&](const auto& id) { return sources.contains(id); });
    return drop;
}

void Timeline::paintClipDrop(juce::Graphics& g, const project::Project& project, juce::Rectangle<int> visible)
{
    if (!gesture_ || !gesture_->drop) return;

    const auto& drop = *gesture_->drop;
    const auto left = std::max(headerWidth, visible.getX());
    const auto top = rowTop(drop.targetRow);
    if (drop.error.isNotEmpty()) {
        const auto width = std::min(340, visible.getRight() - left - 12);
        if (width <= 0) return;

        const auto notice = juce::Rectangle<int>(left + 6, visible.getBottom() - 28, width, 24);
        g.setColour(raised);
        g.fillRect(notice);
        g.setColour(text);
        g.setFont(labelFont());
        g.drawFittedText(drop.error, notice.reduced(8, 0), juce::Justification::centredLeft, 1);
        return;
    }

    if (drop.insertion) {
        g.setColour(accent.withAlpha(0.13f));
        g.fillRect(left, top, visible.getRight() - left, static_cast<int>(drop.newTracks.size()) * defaultTrackHeight);
        g.setColour(accent);
        g.fillRect(left, top, visible.getRight() - left, 2);
    }

    for (const auto& move : drop.moves) {
        visitStoredClip(project, move.clipId, [&](auto clip) {
            auto colour = trackColourOf(project, move.trackId);
            clip.position = move.position;
            clip.trackId = move.trackId;
            auto bounds = clipBounds(project, clip);
            if (drop.insertion) {
                const auto lane = std::ranges::find(drop.newTracks, move.trackId) - drop.newTracks.begin();
                const auto before = drop.insertion->beforeTrack
                    ? std::ranges::find(project.trackOrder, *drop.insertion->beforeTrack) : project.trackOrder.end();
                colour = trackColour(static_cast<std::size_t>(before - project.trackOrder.begin() + lane));

                const auto start = project::secondsAtTicks(project, clip.position);
                const auto end = [&] {
                    if constexpr (std::is_same_v<decltype(clip), project::AudioClip>)
                        return project::audioClipSecondsAtSample(project, clip, clip.playbackLength().value);
                    else
                        return project::secondsAtTicks(project, { clip.position.value + clip.playbackLength().value });
                }();
                bounds = { headerWidth + static_cast<int>(start * zoom()), top + static_cast<int>(lane) * defaultTrackHeight + 4,
                    std::max(2, static_cast<int>((end - start) * zoom())), defaultTrackHeight - 8 };
            }
            if (!bounds.intersects(visible)) return;

            paintClipSurface(g, bounds, colour.withAlpha(0.75f), true);
            g.setColour(background);
            g.setFont(labelFont());
            const auto& track = project.tracks.at(move.trackId);
            const auto name = !drop.insertion ? juce::String::fromUTF8(track.name.c_str())
                : juce::String::fromUTF8(track.kind == project::TrackKind::midi ? "새 MIDI 트랙" : "새 오디오 트랙");
            g.drawFittedText(name, bounds.reduced(8, 0).withHeight(22), juce::Justification::centredLeft, 1);

            if constexpr (std::is_same_v<decltype(clip), project::AudioClip>) {
                g.setColour(colour);
                const auto rate = static_cast<double>(project.assets.at(clip.assetHash).sampleRateHz);
                auto wave = bounds.reduced(4).withTrimmedTop(23);
                if (!wave.isEmpty() && !clip.loop && clip.warp.empty()) {
                    juce::Graphics::ScopedSaveState scoped(g);
                    g.reduceClipRegion(visible);
                    const auto startSample = static_cast<double>(clip.sourceOffset.value);
                    const auto endSample = static_cast<double>(clip.sourceOffset.value + clip.sourceLength.value);
                    thumbnail(clip.assetHash).drawChannels(g, wave, startSample / rate, endSample / rate, 0.75f);
                }
            }
        });
    }

    const auto bar = project::barAt(project, drop.start);
    if (!bar) return;

    const auto meter = std::ranges::upper_bound(project.timeSignatures, drop.start, {}, &project::TimeSignature::position);
    const auto denominator = std::prev(meter)->denominator;
    const auto beatUnits = (drop.start.value - bar->start.value) * denominator;
    const auto unitsPerBeat = 4LL * project.ticksPerQuarter;
    const auto beat = 1 + beatUnits / unitsPerBeat;
    auto label = (drop.copy ? juce::String::fromUTF8("복사 · ") : juce::String {})
        + juce::String(static_cast<juce::int64>(project::barNumber(project, *bar))) + juce::String::fromUTF8("마디 ")
        + juce::String(static_cast<juce::int64>(beat)) + juce::String::fromUTF8("박");
    if (const auto offset = beatUnits % unitsPerBeat / denominator; offset > 0)
        label += " +" + juce::String(static_cast<juce::int64>(offset)) + juce::String::fromUTF8("틱");
    const auto x = headerWidth + static_cast<int>(project::secondsAtTicks(project, drop.start) * zoom());
    const auto y = std::clamp(top - 23, visible.getY(), std::max(visible.getY(), visible.getBottom() - 22));
    const auto labelBounds = juce::Rectangle<int>(x + 4, y, 162, 22).constrainedWithin(visible);
    g.setColour(accent);
    g.fillRect(x, visible.getY(), 1, visible.getHeight());
    g.setColour(raised);
    g.fillRoundedRectangle(labelBounds.toFloat(), 3.0f);
    g.setColour(accent);
    g.setFont(labelFont());
    g.drawFittedText(label, labelBounds.reduced(6, 0), juce::Justification::centredLeft, 1);
}

juce::Point<float> Timeline::scrollClipDrag(const juce::MouseEvent& event)
{
    auto* viewport = findParentComponentOfClass<juce::Viewport>();
    if (!viewport || !viewport->getViewArea().contains(event.getPosition())) {
        beginDragAutoRepeat(0);
        return event.position;
    }

    constexpr int edge = 30;
    constexpr int pixelsPerUpdate = 12;
    constexpr int updateIntervalMs = 24;
    const auto view = viewport->getViewArea();
    if (event.x >= view.getRight() - edge && view.getRight() == getWidth()) {
        const auto maximumWidth = headerWidth + static_cast<int>(86400 * zoom());
        setSize(std::max(getWidth(), std::min(maximumWidth, getWidth() + view.getWidth())), getHeight());
    }

    const auto pointer = viewport->getLocalPoint(this, event.getPosition());
    const auto scrollX = event.x < headerWidth ? edge : pointer.x;
    const auto scrollY = event.y < rulerHeight() ? edge : pointer.y;
    beginDragAutoRepeat(viewport->autoScroll(scrollX, scrollY, edge, pixelsPerUpdate) ? updateIntervalMs : 0);
    return getLocalPoint(viewport, pointer).toFloat() + (event.position - event.getPosition().toFloat());
}

bool Timeline::commitDrop(const ClipDrop& drop, const project::ProjectSnapshot& source, const project::Id& primary)
{
    if (drop.error.isNotEmpty()) {
        if (onDropStatus) onDropStatus(drop.error);
        return false;
    }

    const auto newId = [] { return juce::Uuid().toString().toStdString(); };
    auto planned = project::planDropClips(*source.project, drop.moves, drop.insertion, drop.copy, newId);
    if (auto* issues = std::get_if<project::ValidationIssues>(&planned)) {
        controller_.applyClipCommands(std::move(*issues), source);
        return false;
    }

    auto placement = std::get<project::DroppedClips>(std::move(planned));
    if (placement.edit.commands.empty() || !controller_.applyClipCommands(std::move(placement.edit), source)) return false;

    std::set<project::Id> selection;
    for (const auto& move : drop.moves)
        selection.insert(drop.copy ? placement.copies.at(move.clipId) : move.clipId);
    selectClips(std::move(selection), drop.copy ? placement.copies.at(primary) : primary);
    if (drop.insertion && onDropStatus) {
        const auto latest = controller_.snapshot();
        const auto unconnected = std::ranges::any_of(drop.moves, [&](const auto& move) {
            return latest.project->midiClips.contains(drop.copy ? placement.copies.at(move.clipId) : move.clipId);
        });
        if (unconnected) onDropStatus(juce::String::fromUTF8("새 MIDI 트랙에 악기가 연결되어 있지 않습니다. 트랙 메뉴의 MIDI·악기에서 연결하세요."));
    }
    return true;
}

void Timeline::moveSelectionToNewTracks()
{
    if (selected_.empty() || !canDropClips()) return;

    const auto source = controller_.snapshot();
    ClipDrop drop;
    drop.insertion = project::ClipTrackInsertion {};
    for (const auto& id : selected_) {
        visitStoredClip(*source.project, id, [&](const auto& clip) {
            drop.moves.push_back({ id, clip.trackId, clip.position });
        });
    }
    commitDrop(drop, source, primary_);
}

void Timeline::cancelClipGesture()
{
    if (!gesture_) return;

    const auto originalSize = gesture_->originalSize;
    if (gesture_->mode == DragMode::move) beginDragAutoRepeat(0);
    gesture_.reset();
    setSize(originalSize.x, originalSize.y);
    repaint();
}

void Timeline::focusLost(FocusChangeType)
{
    cancelClipGesture();
}

void Timeline::visibilityChanged()
{
    if (!isShowing()) cancelClipGesture();
}

}
