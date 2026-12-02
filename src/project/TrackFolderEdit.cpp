#include "TrackFolderEdit.h"
#include "AudioClipEdit.h"
#include "ClipLoop.h"
#include "MidiEdit.h"
#include "TakeEdit.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>

namespace ayotbi::project {
namespace {

template <class Visitor>
void visitParents(const Project& project, std::optional<Id> folder, const Visitor& visit)
{
    while (folder) {
        const auto& entry = project.trackFolders.at(*folder);
        if (!visit(*folder, entry)) return;

        folder = entry.parentId;
    }
}

ValidationIssues missing(const Id& id, const char* kind)
{
    return { { id, "missing_object", kind } };
}

std::optional<Id> linkedFolder(const Project& project, const Id& track)
{
    std::optional<Id> group;
    visitParents(project, project.tracks.at(track).folderId, [&](const Id& id, const TrackFolder& folder) {
        if (folder.linkedEditing) group = id;
        return true;
    });
    return group;
}

}

std::vector<TrackRow> arrangementTrackRows(const Project& project)
{
    using Children = std::vector<std::pair<Id, bool>>;
    std::map<std::optional<Id>, Children> children;
    std::map<Id, std::size_t> slot;
    for (std::size_t index = 0; index < project.trackOrder.size(); ++index) {
        const auto& track = project.trackOrder[index];
        const auto& folder = project.tracks.at(track).folderId;
        children[folder].emplace_back(track, false);
        slot.emplace(track, index);
        visitParents(project, folder, [&](const Id& id, const TrackFolder&) {
            return slot.try_emplace(id, index).second;
        });
    }
    for (const auto& [id, folder] : project.trackFolders) {
        children[folder.parentId].emplace_back(id, true);
        slot.try_emplace(id, std::numeric_limits<std::size_t>::max());
    }
    for (auto& [parent, entries] : children) {
        (void)parent;
        std::ranges::stable_sort(entries, {}, [&](const auto& entry) { return slot.at(entry.first); });
    }

    std::vector<TrackRow> rows;
    const auto append = [&](const auto& self, const std::optional<Id>& parent, int depth) -> void {
        const auto found = children.find(parent);
        if (found == children.end()) return;

        for (const auto& [id, isFolder] : found->second) {
            rows.push_back({ id, depth, isFolder });
            if (isFolder && !project.trackFolders.at(id).collapsed) self(self, id, depth + 1);
        }
    };
    append(append, std::nullopt, 0);
    return rows;
}

std::vector<Id> tracksInFolder(const Project& project, const Id& folder)
{
    std::vector<Id> tracks;
    for (const auto& track : project.trackOrder)
        visitParents(project, project.tracks.at(track).folderId, [&](const Id& id, const TrackFolder&) {
            if (folder != id) return true;

            tracks.push_back(track);
            return false;
        });
    return tracks;
}

ClipEditPlan setTrackFolder(const Project& project, const Id& trackId, std::optional<Id> folder)
{
    const auto found = project.tracks.find(trackId);
    if (found == project.tracks.end()) return missing(trackId, "Track does not exist");
    if (folder && !project.trackFolders.contains(*folder)) return missing(*folder, "Track folder does not exist");

    auto track = found->second;
    track.folderId = std::move(folder);
    return Apply { { Put<Track> { trackId, std::move(track), PutMode::replace } } };
}

ClipEditPlan removeTrackFolder(const Project& project, const Id& folder)
{
    const auto found = project.trackFolders.find(folder);
    if (found == project.trackFolders.end()) return missing(folder, "Track folder does not exist");

    const auto& parent = found->second.parentId;
    Apply edit;
    for (const auto& [id, child] : project.trackFolders) {
        if (child.parentId != folder) continue;

        auto folderToMove = child;
        folderToMove.parentId = parent;
        edit.commands.emplace_back(Put<TrackFolder> { id, std::move(folderToMove), PutMode::replace });
    }
    for (const auto& [id, child] : project.tracks) {
        if (child.folderId != folder) continue;

        auto track = child;
        track.folderId = parent;
        edit.commands.emplace_back(Put<Track> { id, std::move(track), PutMode::replace });
    }
    edit.commands.emplace_back(Erase<TrackFolder> { folder });
    return edit;
}

std::set<Id> linkedClips(const Project& project, const Id& anchor)
{
    std::set<Id> selection;
    const auto select = [&](const auto& clip) {
        selection.insert(anchor);
        const auto folder = linkedFolder(project, clip.trackId);
        if (!folder) return;

        const auto members = tracksInFolder(project, *folder);
        const std::set<Id> tracks(members.begin(), members.end());
        const auto append = [&](const auto& entries) {
            for (const auto& [id, entry] : entries)
                if (entry.position == clip.position && tracks.contains(entry.trackId))
                    selection.insert(id);
        };
        append(project.audioClips);
        append(project.midiClips);
    };
    if (const auto audio = project.audioClips.find(anchor); audio != project.audioClips.end()) select(audio->second);
    else if (const auto midi = project.midiClips.find(anchor); midi != project.midiClips.end()) select(midi->second);

    return selection;
}

namespace {

struct EdgeRange {
    std::int64_t minimum, current, maximum;
};

bool isFade(ClipEdge edge)
{
    return edge == ClipEdge::fadeIn || edge == ClipEdge::fadeOut;
}

EdgeRange audioEdgeRange(const Project& project, const AudioClip& clip, ClipEdge edge)
{
    const auto length = clip.playbackLength().value;
    if (edge == ClipEdge::fadeIn) return { 0, clip.fadeIn.value, length - clip.fadeOut.value };
    if (edge == ClipEdge::fadeOut) return { clip.fadeIn.value, length - clip.fadeOut.value, length };

    const auto limit = clip.loop ? clipLoopLengthLimit(clip.sourceLength)
        : project.assets.at(clip.assetHash).length.value - clip.sourceOffset.value;
    if (edge == ClipEdge::end) return { 1, length, limit };

    const auto low = clip.loop ? length - limit : -clip.sourceOffset.value;
    const auto songStart = std::ceil(audioClipSampleAtSeconds(project, clip, 0));
    return { static_cast<std::int64_t>(std::max(static_cast<long double>(low), songStart)), 0, length - 1 };
}

EdgeRange midiEdgeRange(const Project& project, const MidiClip& clip, ClipEdge edge)
{
    const auto length = clip.playbackLength().value;
    const auto limit = clip.loop ? clipLoopLengthLimit(clip.length)
        : project.patterns.at(clip.patternId).length.value - clip.sourceOffset.value;
    const auto remaining = std::numeric_limits<std::int64_t>::max() - clip.position.value;
    if (edge == ClipEdge::end) return { 1, length, std::min(limit, remaining) };

    const auto low = clip.loop ? length - limit : -clip.sourceOffset.value;
    return { std::max(-clip.position.value, low), 0, length - 1 };
}

template <typename Unit>
void trimWindow(Unit& offset, Unit& sourceLength, std::optional<ClipLoop<Unit>>& loop, ClipEdge edge, Unit at)
{
    if (loop) {
        if (edge == ClipEdge::start) loop = sliceClipLoop(sourceLength, *loop, at, Unit { loop->length.value - at.value });
        else loop->length = at;
    } else if (edge == ClipEdge::start) {
        offset.value += at.value;
        sourceLength.value -= at.value;
    } else {
        sourceLength = at;
    }
}

}

// Each recording has its own source rate, loop phase and fade length. The shared
// displacement is measured on the timeline and bounded by the most constrained member.
std::optional<double> clipEdgeSeconds(const Project& project, const Id& id, ClipEdge edge)
{
    if (const auto audio = project.audioClips.find(id); audio != project.audioClips.end()) {
        const auto range = audioEdgeRange(project, audio->second, edge);
        return audioClipSecondsAtSample(project, audio->second, static_cast<long double>(range.current));
    }
    if (const auto midi = project.midiClips.find(id); midi != project.midiClips.end() && !isFade(edge)) {
        const auto& clip = midi->second;
        return secondsAtTicks(project, { clip.position.value + midiEdgeRange(project, clip, edge).current });
    }
    return {};
}

ClipEditPlan editLinkedClipEdge(const Project& project, const Id& anchor, ClipEdge edge, double targetSeconds)
{
    const auto anchorTime = clipEdgeSeconds(project, anchor, edge);
    if (!anchorTime || !std::isfinite(targetSeconds))
        return ValidationIssues { { "clips/" + anchor, "invalid_edge", "편집할 클립과 위치를 확인해주세요." } };

    const auto clips = linkedClips(project, anchor);
    double delta = targetSeconds - *anchorTime;
    const auto constrain = [&](const EdgeRange& range, const auto& seconds) {
        const auto initial = seconds(range.current);
        delta = std::clamp(delta, seconds(range.minimum) - initial, seconds(range.maximum) - initial);
    };
    for (const auto& id : clips) {
        if (const auto audio = project.audioClips.find(id); audio != project.audioClips.end()) {
            const auto& clip = audio->second;
            constrain(audioEdgeRange(project, clip, edge), [&](auto sample) {
                return audioClipSecondsAtSample(project, clip, static_cast<long double>(sample));
            });
        } else if (!isFade(edge)) {
            const auto& clip = project.midiClips.at(id);
            constrain(midiEdgeRange(project, clip, edge), [&](auto tick) { return secondsAtTicks(project, { clip.position.value + tick }); });
        }
    }

    Apply changes;
    if (delta == 0) return changes;
    for (const auto& id : clips) {
        if (const auto audio = project.audioClips.find(id); audio != project.audioClips.end()) {
            auto clip = audio->second;
            const auto range = audioEdgeRange(project, clip, edge);
            const auto time = std::max(0.0, audioClipSecondsAtSample(project, clip, static_cast<long double>(range.current)) + delta);
            const auto sample = std::round(audioClipSampleAtSeconds(project, clip, time));
            const Samples at { sample <= static_cast<long double>(range.minimum) ? range.minimum
                : sample >= static_cast<long double>(range.maximum) ? range.maximum : static_cast<std::int64_t>(sample) };
            if (edge == ClipEdge::fadeIn) clip.fadeIn = at;
            else if (edge == ClipEdge::fadeOut) clip.fadeOut.value = clip.playbackLength().value - at.value;
            else {
                if (edge == ClipEdge::start) {
                    const auto position = ticksAtSeconds(project, time);
                    if (!position) return ValidationIssues { { "clips/" + id, "invalid_edge", "트림 시작 위치가 곡 범위를 벗어났습니다." } };
                    clip.position = *position;
                }
                trimWindow(clip.sourceOffset, clip.sourceLength, clip.loop, edge, at);
                clip.fadeIn.value = std::min(clip.fadeIn.value, clip.playbackLength().value);
                clip.fadeOut.value = std::min(clip.fadeOut.value, clip.playbackLength().value - clip.fadeIn.value);
            }
            if (clip != audio->second) changes.commands.emplace_back(Put<AudioClip> { id, std::move(clip), PutMode::replace });
        } else if (!isFade(edge)) {
            const auto& original = project.midiClips.at(id);
            auto clip = original;
            const auto range = midiEdgeRange(project, clip, edge);
            const auto time = secondsAtTicks(project, { clip.position.value + range.current }) + delta;
            const auto position = ticksAtSeconds(project, std::max(0.0, time));
            if (!position) return ValidationIssues { { "clips/" + id, "invalid_edge", "트림 위치가 곡 범위를 벗어났습니다." } };
            const Ticks at { std::clamp(position->value - clip.position.value, range.minimum, range.maximum) };
            if (edge == ClipEdge::start) clip.position.value += at.value;
            trimWindow(clip.sourceOffset, clip.length, clip.loop, edge, at);
            if (clip != original) changes.commands.emplace_back(Put<MidiClip> { id, std::move(clip), PutMode::replace });
        }
    }
    return changes;
}

ClipEditPlan splitClipsAt(const Project& project, const std::set<Id>& clips, Ticks position, const std::function<Id()>& newId)
{
    if (clips.empty()) return ValidationIssues { { "clips", "empty_selection", "Select clips to split" } };

    Apply edit;
    std::map<Id, std::size_t> splitPatterns;
    for (const auto& id : clips) {
        auto plan = project.audioClips.contains(id)
            ? planAudioClipEdit(project, SplitAudioClip { id, newId(), position })
            : planMidiEdit(project, SplitMidiClip { id, newId(), newId(), newId(), position });
        if (const auto* error = std::get_if<ValidationIssues>(&plan)) return *error;

        const auto midi = project.midiClips.find(id);
        if (midi != project.midiClips.end() && !midi->second.loop) ++splitPatterns[midi->second.patternId];

        auto& commands = std::get<Apply>(plan).commands;
        edit.commands.insert(edit.commands.end(), std::make_move_iterator(commands.begin()), std::make_move_iterator(commands.end()));
    }
    for (const auto& [pattern, count] : splitPatterns) {
        if (count < 2) continue; // The single-clip planner already removes its own unused pattern.

        const auto uses = std::ranges::count_if(project.midiClips, [&patternId = pattern](const auto& entry) {
            return entry.second.patternId == patternId;
        });
        if (static_cast<std::size_t>(uses) == count && !usedByTake(project, pattern))
            edit.commands.emplace_back(Erase<Pattern> { pattern });
    }
    return edit;
}

}
