#include "ClipSelection.h"
#include "AudioClipEdit.h"
#include "MidiEdit.h"
#include "TakeEdit.h"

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
            const auto& asset = project.assets.at(clip.assetHash);
            const auto end = ticksAtSeconds(project, secondsAtTicks(project, clip.position)
                + static_cast<double>(clip.sourceLength.value) / asset.sampleRateHz);
            if (!end) return failure(id, "invalid_range", "The audio clip range cannot be expressed in ticks");

            result.begin = std::min(result.begin, clip.position);
            result.end = std::max(result.end, *end);
        } else if (const auto midi = project.midiClips.find(id); midi != project.midiClips.end()) {
            result.begin = std::min(result.begin, midi->second.position);
            result.end = std::max(result.end, Ticks { midi->second.position.value + midi->second.length.value });
        } else {
            return failure(id, "missing_clip", "A selected clip is unavailable");
        }
    }
    return result;
}

std::variant<PastedClips, ValidationIssues> planPasteClips(
    const Project& project, const ClipClipboard& clipboard, Ticks position, const std::function<Id()>& newId)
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
            auto clip = audio->second;
            clip.position = relocated(clip.position);
            if (!project.assets.contains(clip.assetHash) && restoredAssets.insert(clip.assetHash).second)
                result.edit.commands.push_back(Put<AudioAsset> { clip.assetHash, clipboard.source->assets.at(clip.assetHash) });
            result.edit.commands.push_back(Put<AudioClip> { clipId, std::move(clip) });
        } else {
            auto clip = clipboard.source->midiClips.at(id);
            const auto& sourcePattern = clipboard.source->patterns.at(clip.patternId);
            Pattern pattern { sourcePattern.length, {} };
            for (const auto& [noteId, note] : sourcePattern.notes) {
                (void)noteId;
                if (!pattern.notes.emplace(newId(), note).second)
                    return failure(id, "duplicate_id", "Pasted notes require unique IDs");
            }
            clip.position = relocated(clip.position);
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
