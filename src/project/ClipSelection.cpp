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

            const auto& sourcePattern = clipboard.source->patterns.at(clip.patternId);
            Pattern pattern { sourcePattern.length, {} };
            for (const auto& [noteId, note] : sourcePattern.notes) {
                (void)noteId;
                if (!pattern.notes.emplace(newId(), note).second)
                    return failure(id, "duplicate_id", "Pasted notes require unique IDs");
            }
            for (const auto& [eventId, event] : sourcePattern.controls) {
                (void)eventId;
                if (!pattern.controls.emplace(newId(), event).second)
                    return failure(id, "duplicate_id", "Pasted MIDI controls require unique IDs");
            }
            clip.patternId = newId();
            result.edit.commands.push_back(Put<Pattern> { clip.patternId, std::move(pattern) });
            result.edit.commands.push_back(Put<MidiClip> { clipId, std::move(clip) });
        }
    }
    return result;
}

}
