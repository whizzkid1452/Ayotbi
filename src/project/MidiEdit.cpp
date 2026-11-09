#include "MidiEdit.h"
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
                        const auto remainder = note.position.value % operation.grid.value;
                        const auto floor = note.position.value - remainder;
                        // Round half upward without adding grid/2 near INT64_MAX.
                        const bool up = remainder >= operation.grid.value - remainder;
                        const auto available = pattern.length.value - note.length.value;
                        note.position.value = up && operation.grid.value <= available - floor ? floor + operation.grid.value : floor;
                    }
                }
            }
            return Apply { { Put<Pattern> { clip->second.patternId, std::move(pattern), PutMode::replace } } };
        }
    }, edit);
}
}
