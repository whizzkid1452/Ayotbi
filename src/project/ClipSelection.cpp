#include "ClipSelection.h"
#include "ClipLoop.h"
#include "AudioClipEdit.h"
#include "MidiEdit.h"
#include "TakeEdit.h"
#include "TrackFolderEdit.h"

#include <algorithm>
#include <iterator>
#include <limits>

namespace ayotbi::project {
namespace {

ValidationIssues failure(const Id& id, const char* code, const char* message)
{
    return { { "clips/" + id, code, message } };
}

Track defaultArrangementTrack(TrackKind kind, std::size_t number, std::optional<Id> folder = {})
{
    Track track;
    track.kind = kind;
    track.name = std::string(kind == TrackKind::midi ? "MIDI " : "Audio ") + std::to_string(number);
    track.folderId = std::move(folder);
    return track;
}

void appendTrack(Apply& edit, const Id& trackId, const Id& outputId, const Track& track)
{
    edit.commands.emplace_back(Put<Track> { trackId, track });
    edit.commands.emplace_back(Put<Route> { outputId, Route { trackId, {} } });
}

std::optional<Put<Pattern>> copyPattern(const Pattern& source, const std::function<Id()>& newId)
{
    Pattern result { source.length, {} };
    for (const auto& [id, note] : source.notes)
        if (!result.notes.emplace(newId(), note).second) return {};
    for (const auto& [id, event] : source.controls)
        if (!result.controls.emplace(newId(), event).second) return {};

    return Put<Pattern> { newId(), std::move(result) };
}

std::optional<Id> clipTrack(const Project& project, const Id& id)
{
    if (const auto clip = project.audioClips.find(id); clip != project.audioClips.end()) return clip->second.trackId;
    if (const auto clip = project.midiClips.find(id); clip != project.midiClips.end()) return clip->second.trackId;
    return {};
}

}

std::optional<ClipSourceOffset> clipSourceOffset(const Project& project, const Id& id)
{
    if (linkedClips(project, id).size() > 1) return {};

    if (const auto audio = project.audioClips.find(id); audio != project.audioClips.end()) {
        const auto& clip = audio->second;
        const auto asset = project.assets.find(clip.assetHash);
        if (asset == project.assets.end() || !clip.warp.empty()) return {};

        return ClipSourceOffset { ClipSourceOffset::Unit::samples, clip.sourceOffset.value,
            asset->second.length.value - clip.sourceLength.value };
    }
    if (const auto midi = project.midiClips.find(id); midi != project.midiClips.end()) {
        const auto& clip = midi->second;
        const auto pattern = project.patterns.find(clip.patternId);
        if (pattern == project.patterns.end()) return {};

        return ClipSourceOffset { ClipSourceOffset::Unit::ticks, clip.sourceOffset.value,
            pattern->second.length.value - clip.length.value };
    }

    return {};
}

ClipEditPlan planSlipClip(const Project& project, const Id& id, std::int64_t sourceOffset)
{
    const auto range = clipSourceOffset(project, id);
    if (!range) return failure(id, "clip_slip_unavailable", "이 클립은 원본 시작 위치를 옮길 수 없습니다.");
    if (sourceOffset < 0 || sourceOffset > range->maximum)
        return failure(id, "invalid_slip_offset", "원본 시작 위치를 허용 범위 안으로 입력해주세요.");
    if (sourceOffset == range->current) return Apply {};

    if (range->unit == ClipSourceOffset::Unit::samples) {
        const auto& clip = project.audioClips.at(id);
        return planAudioClipEdit(project, TrimAudioClip { id, clip.position, { sourceOffset }, clip.sourceLength, clip.loop });
    }

    const auto& clip = project.midiClips.at(id);
    return planMidiEdit(project, TrimMidiClip { id, clip.position, { sourceOffset }, clip.length, clip.loop });
}

ClipEditPlan planClipRepetition(const Project& project, const Id& id, int count)
{
    if (count < 1 || count > maxClipRepetitions)
        return failure(id, "invalid_repetitions", "클립 반복 횟수가 유효하지 않습니다.");

    const auto repeat = [&](auto clip, auto period) -> ClipEditPlan {
        if (period.value <= 0 || period.value > std::numeric_limits<std::int64_t>::max() / count)
            return failure(id, "invalid_repeat_length", "클립의 반복 범위가 너무 깁니다.");

        clip.loop.reset();
        if (count > 1) clip.loop = ClipLoop<decltype(period)> { {}, { period.value * count } };
        if constexpr (requires { clip.fadeIn; }) {
            const auto length = clip.playbackLength().value;
            clip.fadeIn.value = std::min(clip.fadeIn.value, length);
            clip.fadeOut.value = std::min(clip.fadeOut.value, length - clip.fadeIn.value);
        }

        return Apply { { Put<decltype(clip)> { id, std::move(clip), PutMode::replace } } };
    };

    if (const auto found = project.audioClips.find(id); found != project.audioClips.end())
        return repeat(found->second, found->second.sourceLength);
    if (const auto found = project.midiClips.find(id); found != project.midiClips.end())
        return repeat(found->second, found->second.length);

    return failure(id, "missing_clip", "반복할 클립을 찾을 수 없습니다.");
}

ClipEditPlan planMoveClips(const Project& project, std::span<const ClipMove> moves)
{
    if (moves.empty()) return failure({}, "empty_selection", "Select clips to move");

    Apply result;
    std::set<Id> ids;
    for (const auto& move : moves) {
        if (!ids.insert(move.clipId).second)
            return failure(move.clipId, "duplicate_clip", "A clip can only be moved once per request");

        auto planned = project.audioClips.contains(move.clipId)
            ? planAudioClipEdit(project, MoveAudioClip { move.clipId, move.trackId, move.position })
            : planMidiEdit(project, MoveMidiClip { move.clipId, move.trackId, move.position });
        if (auto* issues = std::get_if<ValidationIssues>(&planned)) return std::move(*issues);

        auto& commands = std::get<Apply>(planned).commands;
        result.commands.insert(result.commands.end(),
            std::make_move_iterator(commands.begin()), std::make_move_iterator(commands.end()));
    }
    return result;
}

Apply planAddArrangementTrack(const Project& project, TrackKind kind, const std::function<Id()>& newId)
{
    Apply edit;
    auto order = project.trackOrder;
    const auto trackId = newId();
    order.push_back(trackId);

    appendTrack(edit, trackId, newId(), defaultArrangementTrack(kind, order.size()));
    edit.commands.emplace_back(SetTrackOrder { std::move(order) });
    return edit;
}

std::variant<DroppedClips, ValidationIssues> planDropClips(
    const Project& project, std::span<const ClipMove> requested, std::optional<ClipTrackInsertion> insertion,
    bool copy, const std::function<Id()>& newId)
{
    if (requested.empty()) return failure({}, "empty_selection", "배치할 리전을 선택해주세요.");

    std::set<Id> sourceTracks;
    for (const auto& move : requested) {
        const auto source = clipTrack(project, move.clipId);
        if (!source) return failure(move.clipId, "missing_clip", "리전을 찾을 수 없습니다.");

        const auto target = project.tracks.find(move.trackId);
        const auto& origin = project.tracks.at(*source);
        if (target == project.tracks.end() || target->second.kind != origin.kind || (insertion && move.trackId != *source))
            return failure(move.clipId, "invalid_destination", "같은 종류의 트랙에 리전을 놓아주세요.");
        if (origin.frozen || target->second.frozen)
            return failure(move.clipId, "frozen_track", "동결된 트랙의 리전은 배치할 수 없습니다.");
        if ((insertion || move.trackId != *source) && linkedClips(project, move.clipId).size() > 1)
            return failure(move.clipId, "linked_clips", "연결 편집 중인 리전은 원래 트랙에서만 움직일 수 있습니다.");

        sourceTracks.insert(*source);
    }

    DroppedClips result;
    std::vector<ClipMove> moves(requested.begin(), requested.end());
    std::optional<Project> candidate;
    if (insertion) {
        auto order = project.trackOrder;
        const auto before = insertion->beforeTrack ? std::ranges::find(order, *insertion->beforeTrack) : order.end();
        if ((insertion->beforeTrack && before == order.end())
            || (before != order.end() && project.tracks.at(*before).folderId != insertion->folder)
            || (insertion->folder && !project.trackFolders.contains(*insertion->folder)))
            return failure({}, "invalid_track_insertion", "새 트랙을 삽입할 위치를 확인해주세요.");

        candidate = project;
        std::map<Id, Id> newTracks;
        std::vector<Id> inserted;
        const auto orderIndex = static_cast<std::size_t>(before - order.begin());
        for (const auto& source : project.trackOrder) {
            if (!sourceTracks.contains(source)) continue;

            const auto trackId = newId();
            const auto track = defaultArrangementTrack(project.tracks.at(source).kind,
                project.trackOrder.size() + inserted.size() + 1, insertion->folder);
            if (!candidate->tracks.emplace(trackId, track).second)
                return failure(source, "duplicate_track", "새 트랙의 ID가 이미 사용 중입니다.");

            appendTrack(result.edit, trackId, newId(), track);
            newTracks.emplace(source, trackId);
            inserted.push_back(trackId);
        }
        order.insert(order.begin() + static_cast<std::ptrdiff_t>(orderIndex), inserted.begin(), inserted.end());
        result.edit.commands.emplace_back(SetTrackOrder { std::move(order) });
        for (auto& move : moves) move.trackId = newTracks.at(move.trackId);
    }

    const auto unchanged = [&](const ClipMove& move) {
        if (const auto found = project.audioClips.find(move.clipId); found != project.audioClips.end())
            return found->second.trackId == move.trackId && found->second.position == move.position;
        const auto& clip = project.midiClips.at(move.clipId);
        return clip.trackId == move.trackId && clip.position == move.position;
    };
    if (!copy && !insertion && std::ranges::all_of(moves, unchanged)) return result;

    auto placement = planMoveClips(candidate ? *candidate : project, moves);
    if (auto* issues = std::get_if<ValidationIssues>(&placement)) return std::move(*issues);
    auto& commands = std::get<Apply>(placement).commands;
    for (auto& command : commands) {
        if (copy) {
            if (auto* audio = std::get_if<Put<AudioClip>>(&command)) {
                const auto id = newId();
                result.copies.emplace(audio->id, id);
                audio->id = id;
                audio->mode = PutMode::create;
            } else if (auto* midi = std::get_if<Put<MidiClip>>(&command)) {
                auto pattern = copyPattern(project.patterns.at(midi->value.patternId), newId);
                if (!pattern) return failure(midi->id, "duplicate_id", "MIDI 복사에 사용할 ID가 중복됩니다.");

                const auto id = newId();
                result.copies.emplace(midi->id, id);
                midi->id = id;
                midi->mode = PutMode::create;
                midi->value.patternId = pattern->id;
                result.edit.commands.emplace_back(std::move(*pattern));
            }
        }
        result.edit.commands.push_back(std::move(command));
    }
    return result;
}

ClipEditPlan planDeleteClips(const Project& project, const std::set<Id>& ids)
{
    if (ids.empty()) return failure({}, "empty_selection", "Select clips to delete");

    Apply result;
    std::set<Id> patterns;
    for (const auto& id : ids) {
        if (project.audioClips.contains(id)) {
            result.commands.push_back(Erase<AudioClip> { id });
        } else if (const auto midi = project.midiClips.find(id); midi != project.midiClips.end()) {
            result.commands.push_back(Erase<MidiClip> { id });
            patterns.insert(midi->second.patternId);
        } else {
            return failure(id, "missing_clip", "A selected clip is unavailable");
        }
    }

    for (const auto& [id, clip] : project.midiClips)
        if (!ids.contains(id)) patterns.erase(clip.patternId);
    for (const auto& pattern : patterns)
        if (!usedByTake(project, pattern)) result.commands.push_back(Erase<Pattern> { pattern });
    return result;
}

std::variant<ClipClipboard, ValidationIssues> copyClips(const ProjectSnapshot& source, const std::set<Id>& ids)
{
    if (ids.empty()) return failure({}, "empty_selection", "Select clips to copy");

    const auto& project = *source.project;
    ClipClipboard result { source.project, ids, { std::numeric_limits<std::int64_t>::max() }, {} };
    for (const auto& id : ids) {
        if (const auto audio = project.audioClips.find(id); audio != project.audioClips.end()) {
            const auto& clip = audio->second;
            const auto length = static_cast<long double>(clip.playbackLength().value);
            const auto end = ticksAtSeconds(project, audioClipSecondsAtSample(project, clip, length));
            if (!end) return failure(id, "invalid_range", "The audio clip range cannot be expressed in ticks");

            result.begin = std::min(result.begin, clip.position);
            result.end = std::max(result.end, *end);
        } else if (const auto midi = project.midiClips.find(id); midi != project.midiClips.end()) {
            result.begin = std::min(result.begin, midi->second.position);
            result.end = std::max(result.end, Ticks { midi->second.position.value + midi->second.playbackLength().value });
        } else {
            return failure(id, "missing_clip", "A selected clip is unavailable");
        }
    }
    return result;
}

std::variant<PastedClips, ValidationIssues> planPasteClips(
    const Project& project, const ClipClipboard& clipboard, Ticks position, const std::function<Id()>& newId, MidiPasteMode mode)
{
    if (project.id != clipboard.source->id)
        return failure({}, "different_project", "Paste clips into their original project");
    if (position.value < 0 || clipboard.end.value - clipboard.begin.value
        > std::numeric_limits<std::int64_t>::max() - position.value)
        return failure({}, "invalid_range", "Pasted clips exceed the supported tick range");

    PastedClips result;
    std::set<std::string> restoredAssets;
    const auto relocated = [&](Ticks from) { return Ticks { position.value + (from.value - clipboard.begin.value) }; };
    for (const auto& id : clipboard.ids) {
        const auto clipId = newId();
        result.ids.insert(clipId);
        if (const auto audio = clipboard.source->audioClips.find(id); audio != clipboard.source->audioClips.end()) {
            if (mode == MidiPasteMode::linkPattern)
                return failure(id, "invalid_alias_selection", "연결 복제하려면 MIDI 클립을 선택해주세요.");

            auto clip = audio->second;
            clip.position = relocated(clip.position);
            if (!project.assets.contains(clip.assetHash) && restoredAssets.insert(clip.assetHash).second)
                result.edit.commands.push_back(Put<AudioAsset> { clip.assetHash, clipboard.source->assets.at(clip.assetHash) });
            result.edit.commands.push_back(Put<AudioClip> { clipId, std::move(clip) });
        } else {
            auto clip = clipboard.source->midiClips.at(id);
            clip.position = relocated(clip.position);
            if (mode == MidiPasteMode::linkPattern) {
                if (!project.patterns.contains(clip.patternId))
                    return failure(id, "missing_alias_pattern", "연결할 MIDI 패턴을 찾을 수 없습니다.");

                result.edit.commands.push_back(Put<MidiClip> { clipId, std::move(clip) });
                continue;
            }

            auto pattern = copyPattern(clipboard.source->patterns.at(clip.patternId), newId);
            if (!pattern) return failure(id, "duplicate_id", "Pasted MIDI events require unique IDs");

            clip.patternId = pattern->id;
            result.edit.commands.emplace_back(std::move(*pattern));
            result.edit.commands.push_back(Put<MidiClip> { clipId, std::move(clip) });
        }
    }
    return result;
}

}
