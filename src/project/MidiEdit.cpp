#include "MidiEdit.h"
#include "TimeGrid.h"

#include <algorithm>
#include <set>
#include <limits>
#include <type_traits>

namespace ayotbi::project {
namespace {
MidiEditResult failure(const Id& id, const char* code, const char* message)
{
    return ValidationIssues { { "midiClips/" + id, code, message } };
}
bool freshId(const Project& project, const Id& id)
{
    if (!isObjectId(id)) return false;
    if (id == project.id || project.tracks.contains(id) || project.audioClips.contains(id) || project.patterns.contains(id)
        || project.midiClips.contains(id) || project.plugins.contains(id) || project.routes.contains(id) || project.automation.contains(id)) return false;
    for (const auto& point : project.tempoMap) if (point.id == id) return false;
    for (const auto& point : project.timeSignatures) if (point.id == id) return false;
    for (const auto& [patternId, pattern] : project.patterns) { (void)patternId; if (pattern.notes.contains(id)) return false; }
    for (const auto& [laneId, lane] : project.automation) { (void)laneId; if (lane.points.contains(id)) return false; }
    return true;
}

void eraseUnusedPattern(const Project& project, const Id& clipId, const Id& patternId, Apply& apply)
{
    const auto inUse = std::any_of(project.midiClips.begin(), project.midiClips.end(), [&](const auto& entry) {
        return entry.first != clipId && entry.second.patternId == patternId;
    });
    if (!inUse) apply.commands.push_back(Erase<Pattern> { patternId });
}

Pattern slicePattern(const Pattern& source, Ticks start, Ticks length, const Id& patternId)
{
    Pattern result { length, {} };
    const auto limit = start.value + length.value;
    for (const auto& [id, note] : source.notes) {
        (void)id;
        const auto begin = std::max(start.value, note.position.value);
        const auto end = std::min(limit, note.position.value + note.length.value);
        if (begin >= end) continue;

        auto copied = note;
        copied.position = { begin - start.value };
        copied.length = { end - begin };
        result.notes.emplace(patternId + "-note-" + std::to_string(result.notes.size() + 1), copied);
    }
    return result;
}

MidiEditResult splitClip(const Project& project, const MidiClip& source, const Pattern& pattern, const SplitMidiClip& split)
{
    if (split.position <= source.position || split.position.value - source.position.value >= source.length.value)
        return failure(split.clipId, "invalid_split", "Split must be strictly inside the MIDI clip");

    const std::set<Id> newIds { split.rightClipId, split.leftPatternId, split.rightPatternId };
    if (newIds.size() != 3 || std::any_of(newIds.begin(), newIds.end(), [&](const auto& id) { return !freshId(project, id); }))
        return failure(split.clipId, "duplicate_id", "Split requires fresh MIDI clip and pattern IDs");

    const Ticks leftLength { split.position.value - source.position.value };
    const Ticks rightLength { source.length.value - leftLength.value };
    const Ticks rightStart { source.sourceOffset.value + leftLength.value };
    auto left = slicePattern(pattern, source.sourceOffset, leftLength, split.leftPatternId);
    auto right = slicePattern(pattern, rightStart, rightLength, split.rightPatternId);

    Apply result { {
        Put<Pattern> { split.leftPatternId, std::move(left) },
        Put<Pattern> { split.rightPatternId, std::move(right) },
        Put<MidiClip> { split.clipId, { source.trackId, split.leftPatternId, source.position, {}, leftLength }, PutMode::replace },
        Put<MidiClip> { split.rightClipId, { source.trackId, split.rightPatternId, split.position, {}, rightLength } }
    } };
    eraseUnusedPattern(project, split.clipId, source.patternId, result);
    return result;
}

}

bool validMidiNote(const Note& note, Ticks length)
{
    return note.position.value >= 0 && note.length.value > 0 && note.position.value <= length.value
        && note.length.value <= length.value - note.position.value
        && note.pitch >= 0 && note.pitch <= 127 && note.velocity >= 1 && note.velocity <= 127;
}

MidiEditResult planMidiEdit(const Project& project, const MidiEdit& edit)
{
    return std::visit([&](const auto& operation) -> MidiEditResult {
        using Operation = std::decay_t<decltype(operation)>;
        if constexpr (std::is_same_v<Operation, CreateMidiClip>) {
            const auto track = project.tracks.find(operation.trackId);
            if (track == project.tracks.end() || track->second.kind != TrackKind::midi || operation.position.value < 0 || operation.length.value <= 0
                || operation.length.value > std::numeric_limits<std::int64_t>::max() - operation.position.value)
                return failure(operation.clipId, "invalid_midi_clip", "MIDI clips require a MIDI track and a valid position/length");
            if (!freshId(project, operation.clipId) || !freshId(project, operation.patternId) || operation.clipId == operation.patternId)
                return failure(operation.clipId, "duplicate_id", "New MIDI clip and pattern require unique IDs");
            return Apply { { Put<Pattern> { operation.patternId, { operation.length, {} } },
                Put<MidiClip> { operation.clipId, { operation.trackId, operation.patternId, operation.position, {}, operation.length } } } };
        } else if constexpr (std::is_same_v<Operation, MoveMidiClip>) {
            const auto found = project.midiClips.find(operation.clipId);
            if (found == project.midiClips.end()) return failure(operation.clipId, "missing_midi_clip", "MIDI clip is unavailable");

            auto clip = found->second;
            const auto track = project.tracks.find(operation.trackId);
            if (track == project.tracks.end() || track->second.kind != TrackKind::midi || operation.position.value < 0
                || clip.length.value > std::numeric_limits<std::int64_t>::max() - operation.position.value)
                return failure(operation.clipId, "invalid_destination", "MIDI clips require a MIDI track and a valid position");

            clip.trackId = operation.trackId;
            clip.position = operation.position;
            return Apply { { Put<MidiClip> { operation.clipId, std::move(clip), PutMode::replace } } };
        } else {
            const auto clip = project.midiClips.find(operation.clipId);
            if (clip == project.midiClips.end()) return failure(operation.clipId, "missing_midi_clip", "MIDI clip is unavailable");
            const auto found = project.patterns.find(clip->second.patternId);
            if (found == project.patterns.end()) return failure(operation.clipId, "missing_pattern", "MIDI pattern is unavailable");
            if constexpr (std::is_same_v<Operation, TrimMidiClip>) {
                if (operation.position.value < 0 || operation.sourceOffset.value < 0 || operation.length.value <= 0
                    || operation.sourceOffset > found->second.length
                    || operation.length.value > found->second.length.value - operation.sourceOffset.value
                    || operation.length.value > std::numeric_limits<std::int64_t>::max() - operation.position.value)
                    return failure(operation.clipId, "invalid_trim", "Trim must fit within the source MIDI pattern");

                auto updated = clip->second;
                updated.position = operation.position;
                updated.sourceOffset = operation.sourceOffset;
                updated.length = operation.length;
                return Apply { { Put<MidiClip> { operation.clipId, std::move(updated), PutMode::replace } } };
            } else if constexpr (std::is_same_v<Operation, SplitMidiClip>) {
                return splitClip(project, clip->second, found->second, operation);
            } else if constexpr (std::is_same_v<Operation, DeleteMidiClip>) {
                Apply result { { Erase<MidiClip> { operation.clipId } } };
                eraseUnusedPattern(project, operation.clipId, clip->second.patternId, result);
                return result;
            } else {
                auto pattern = found->second;
                if constexpr (std::is_same_v<Operation, AddMidiNote>) {
                    if (!freshId(project, operation.noteId)) return failure(operation.clipId, "duplicate_id", "New MIDI note requires a unique ID");
                    if (!validMidiNote(operation.note, pattern.length)) return failure(operation.clipId, "invalid_note", "Note must fit the pattern with pitch 0-127 and velocity 1-127");
                    pattern.notes.emplace(operation.noteId, operation.note);
                } else if constexpr (std::is_same_v<Operation, ReplaceMidiNotes>) {
                    if (operation.notes.empty()) return failure(operation.clipId, "missing_notes", "Select MIDI notes to edit");
                    for (const auto& [id, note] : operation.notes) {
                        if (!pattern.notes.contains(id)) return failure(operation.clipId, "missing_note", "A selected MIDI note is unavailable");
                        if (!validMidiNote(note, pattern.length)) return failure(operation.clipId, "invalid_note", "Note must fit the pattern with pitch 0-127 and velocity 1-127");
                        pattern.notes.at(id) = note;
                    }
                } else {
                    if (operation.noteIds.empty()) return failure(operation.clipId, "missing_notes", "Select MIDI notes to edit");
                    std::set<Id> selected;
                    for (const auto& id : operation.noteIds)
                        if (!pattern.notes.contains(id) || !selected.insert(id).second)
                            return failure(operation.clipId, "missing_note", "Selected MIDI notes must exist and be unique");
                    if constexpr (std::is_same_v<Operation, EraseMidiNotes>) {
                        for (const auto& id : selected) pattern.notes.erase(id);
                    } else if constexpr (std::is_same_v<Operation, QuantizeMidiNotes>) {
                        if (operation.grid.value <= 0) return failure(operation.clipId, "invalid_grid", "Quantize grid must be positive");
                        for (const auto& id : selected) {
                            auto& note = pattern.notes.at(id);
                            const auto snapped = snapTicks(note.position, operation.grid);
                            const auto available = pattern.length.value - note.length.value;
                            note.position = snapped.value <= available
                                ? snapped : Ticks { note.position.value - note.position.value % operation.grid.value };
                        }
                    }
                }
                return Apply { { Put<Pattern> { clip->second.patternId, std::move(pattern), PutMode::replace } } };
            }
        }
    }, edit);
}
}
