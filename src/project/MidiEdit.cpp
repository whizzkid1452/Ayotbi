#include "MidiEdit.h"
#include "ClipLoop.h"
#include "TimeGrid.h"
#include "TakeEdit.h"

#include <algorithm>
#include <set>
#include <limits>
#include <type_traits>

namespace ayotbi::project {
namespace {
ValidationIssues failure(const Id& id, const char* code, const char* message)
{
    return ValidationIssues { { "midiClips/" + id, code, message } };
}
bool freshId(const Project& project, const Id& id)
{
    if (!isObjectId(id)) return false;
    if (id == project.id || project.tracks.contains(id) || project.audioClips.contains(id) || project.patterns.contains(id)
        || project.midiClips.contains(id) || project.plugins.contains(id) || project.routes.contains(id) || project.automation.contains(id)
        || project.markers.contains(id) || project.trackFolders.contains(id) || isTakeObjectId(project, id)) return false;
    for (const auto& point : project.tempoMap) if (point.id == id) return false;
    for (const auto& point : project.timeSignatures) if (point.id == id) return false;
    for (const auto& [patternId, pattern] : project.patterns) { (void)patternId; if (pattern.notes.contains(id) || pattern.controls.contains(id)) return false; }
    for (const auto& [laneId, lane] : project.automation) { (void)laneId; if (lane.points.contains(id)) return false; }
    return true;
}

void eraseUnusedPattern(const Project& project, const Id& clipId, const Id& patternId, Apply& apply)
{
    const auto inUse = std::any_of(project.midiClips.begin(), project.midiClips.end(), [&](const auto& entry) {
        return entry.first != clipId && entry.second.patternId == patternId;
    });
    if (!inUse && !usedByTake(project, patternId)) apply.commands.push_back(Erase<Pattern> { patternId });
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
    int order = 0;
    for (auto event : sliceMidiControls(source, start, length)) {
        event.order = order++;
        result.controls.emplace(patternId + "-cc-" + std::to_string(order), event);
    }

    return result;
}

MidiEditResult splitClip(const Project& project, const MidiClip& source, const Pattern& pattern, const SplitMidiClip& split)
{
    const auto length = source.playbackLength().value;
    if (split.position <= source.position || split.position.value - source.position.value >= length)
        return failure(split.clipId, "invalid_split", "Split must be strictly inside the MIDI clip");

    if (source.loop) {
        if (!freshId(project, split.rightClipId))
            return failure(split.clipId, "duplicate_id", "Split requires a fresh MIDI clip ID");

        const Ticks leftLength { split.position.value - source.position.value };
        auto left = source;
        auto right = source;
        left.loop->length = leftLength;
        right.position = split.position;
        right.loop = sliceClipLoop(source.length, *source.loop, leftLength, Ticks { length - leftLength.value });
        return Apply { { Put<MidiClip> { split.clipId, std::move(left), PutMode::replace },
            Put<MidiClip> { split.rightClipId, std::move(right) } } };
    }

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

std::vector<MidiControl> sliceMidiControls(const Pattern& pattern, Ticks start, Ticks length)
{
    std::vector<MidiControl> ordered;
    ordered.reserve(pattern.controls.size());
    for (const auto& entry : pattern.controls) ordered.push_back(entry.second);
    std::stable_sort(ordered.begin(), ordered.end(), [](const auto& a, const auto& b) {
        return std::pair { a.position, a.order } < std::pair { b.position, b.order };
    });

    std::map<int, MidiControl> initial;
    std::vector<MidiControl> result;
    for (auto event : ordered) {
        if (event.position < start) {
            if (event.controller < 120 && event.controller != 96 && event.controller != 97)
                initial.insert_or_assign(event.controller, event);
            continue;
        }
        event.position.value -= start.value;
        if (event.position >= length) break;
        if (event.position.value == 0) initial.erase(event.controller);
        result.push_back(event);
    }

    std::vector<MidiControl> chased;
    for (const auto& entry : initial) chased.push_back(entry.second);
    std::stable_sort(chased.begin(), chased.end(), [](const auto& a, const auto& b) {
        return std::pair { a.position, a.order } < std::pair { b.position, b.order };
    });
    for (auto& event : chased) event.position = {};
    result.insert(result.begin(), chased.begin(), chased.end());
    return result;
}

MidiEditResult planMidiCapture(const Project& project, Apply recording, const MidiCaptureOptions& options)
{
    if (options.inputGrid.value == 0 && !options.overdubClip) return recording;
    if (options.inputGrid.value < 0)
        return failure({}, "invalid_input_grid", "MIDI input quantization grid must be nonnegative");

    std::optional<MidiClip> target;
    Pattern overdub;
    if (options.overdubClip) {
        const auto found = project.midiClips.find(*options.overdubClip);
        if (found == project.midiClips.end() || found->second.length.value > std::numeric_limits<std::int64_t>::max() - found->second.position.value)
            return failure(*options.overdubClip, "invalid_overdub_target", "Choose an existing MIDI clip with a valid edit range");

        target = found->second;
        if (target->loop) {
            target->sourceOffset.value += target->loop->phase.value;
            target->length.value = std::min(target->length.value - target->loop->phase.value, target->loop->length.value);
        }
        overdub = project.patterns.at(target->patternId);
    }

    std::map<Id, Pattern*> capturedPatterns;
    for (auto& command : recording.commands)
        if (auto* pattern = std::get_if<Put<Pattern>>(&command))
            capturedPatterns.emplace(pattern->id, &pattern->value);

    for (auto& command : recording.commands) {
        const auto* put = std::get_if<Put<MidiClip>>(&command);
        if (!put) continue;

        const auto& clip = put->value;
        const auto source = capturedPatterns.find(clip.patternId);
        if (source == capturedPatterns.end() || clip.sourceOffset.value != 0 || clip.length != source->second->length
            || clip.position.value < 0 || clip.length.value <= 0
            || clip.length.value > std::numeric_limits<std::int64_t>::max() - clip.position.value)
            return failure(put->id, "invalid_capture_range", "Recorded MIDI must have a valid clip and pattern range");
        if (target && clip.trackId != target->trackId)
            return failure(put->id, "wrong_overdub_track", "Recorded MIDI must use the overdub clip's track");

        const auto clipEnd = clip.position.value + clip.length.value;
        for (auto& [id, note] : source->second->notes) {
            if (!validMidiNote(note, clip.length))
                return failure(put->id, "invalid_capture_note", "Recorded MIDI note exceeds its clip range");

            if (options.inputGrid.value > 0) {
                const auto absolute = project::snapTicks({ clip.position.value + note.position.value }, options.inputGrid).value;
                note.position.value = std::clamp(absolute, clip.position.value, clipEnd - note.length.value) - clip.position.value;
            }
            if (!target) continue;

            const auto begin = clip.position.value + note.position.value;
            const auto first = std::max(begin, target->position.value);
            const auto last = std::min(begin + note.length.value, target->position.value + target->length.value);
            if (first >= last) continue;

            auto edited = note;
            edited.position.value = target->sourceOffset.value + (first - target->position.value);
            edited.length.value = last - first;
            if (!overdub.notes.emplace(id, edited).second)
                return failure(put->id, "duplicate_capture_note", "Recorded MIDI note ID already exists in the overdub pattern");
        }
        if (!target) continue;

        for (const auto& [id, event] : source->second->controls) {
            if (!validMidiControl(event, clip.length))
                return failure(put->id, "invalid_capture_control", "Recorded MIDI controller event exceeds its clip range");

            const auto offset = clip.position.value + event.position.value - target->position.value;
            if (offset < 0 || offset >= target->length.value) continue;

            auto edited = event;
            edited.position.value = target->sourceOffset.value + offset;
            if (!overdub.controls.emplace(id, edited).second)
                return failure(put->id, "duplicate_capture_control", "Recorded MIDI controller ID already exists in the overdub pattern");
        }
    }
    if (!target) return recording;
    if (overdub == project.patterns.at(target->patternId)) return Apply {};

    return Apply { { Put<Pattern> { target->patternId, std::move(overdub), PutMode::replace } } };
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
                || clip.playbackLength().value > std::numeric_limits<std::int64_t>::max() - operation.position.value)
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
                    || (operation.loop ? operation.loop->length.value : operation.length.value)
                        > std::numeric_limits<std::int64_t>::max() - operation.position.value)
                    return failure(operation.clipId, "invalid_trim", "Trim must fit within the source MIDI pattern");
                if (operation.loop && !validClipLoop(operation.length, *operation.loop))
                    return failure(operation.clipId, "invalid_clip_loop", "MIDI 반복 범위가 유효하지 않습니다.");

                auto updated = clip->second;
                updated.position = operation.position;
                updated.sourceOffset = operation.sourceOffset;
                updated.length = operation.length;
                updated.loop = operation.loop;
                return Apply { { Put<MidiClip> { operation.clipId, std::move(updated), PutMode::replace } } };
            } else if constexpr (std::is_same_v<Operation, SplitMidiClip>) {
                return splitClip(project, clip->second, found->second, operation);
            } else if constexpr (std::is_same_v<Operation, DeleteMidiClip>) {
                Apply result { { Erase<MidiClip> { operation.clipId } } };
                eraseUnusedPattern(project, operation.clipId, clip->second.patternId, result);
                return result;
            } else {
                auto pattern = found->second;
                if constexpr (std::is_same_v<Operation, AddMidiNote> || std::is_same_v<Operation, AddMidiNotes>) {
                    const auto insert = [&](const Id& id, const Note& note) -> ValidationIssues {
                        if (!freshId(project, id)) return failure(operation.clipId, "duplicate_id", "New MIDI note requires a unique ID");
                        if (!validMidiNote(note, pattern.length))
                            return failure(operation.clipId, "invalid_note", "Note must fit the pattern with pitch 0-127 and velocity 1-127");

                        pattern.notes.emplace(id, note);
                        return {};
                    };
                    if constexpr (std::is_same_v<Operation, AddMidiNote>) {
                        if (auto errors = insert(operation.noteId, operation.note); !errors.empty()) return errors;
                    } else {
                        if (operation.notes.empty()) return failure(operation.clipId, "missing_notes", "MIDI notes required");
                        for (const auto& [id, note] : operation.notes)
                            if (auto errors = insert(id, note); !errors.empty()) return errors;
                    }
                } else if constexpr (std::is_same_v<Operation, SetMidiControl>) {
                    if ((operation.mode != PutMode::create && operation.mode != PutMode::replace)
                        || (operation.mode == PutMode::create && !freshId(project, operation.eventId))
                        || (operation.mode == PutMode::replace && !pattern.controls.contains(operation.eventId)))
                        return failure(operation.clipId, "invalid_control_id", "MIDI 이벤트 ID를 확인해주세요.");
                    if (!validMidiControl(operation.control, pattern.length))
                        return failure(operation.clipId, "invalid_midi_control", "패턴 위치와 CC 또는 피치벤드 값의 범위를 확인해주세요.");

                    pattern.controls.insert_or_assign(operation.eventId, operation.control);
                } else if constexpr (std::is_same_v<Operation, EraseMidiControl>) {
                    if (pattern.controls.erase(operation.eventId) != 1)
                        return failure(operation.clipId, "missing_control", "선택한 MIDI 이벤트를 찾을 수 없습니다.");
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
                        if (const auto error = quantizeMidiNotes(pattern, selected, operation.grid, operation.options))
                            return failure(operation.clipId, error->code.c_str(), error->message.c_str());
                    }
                }
                return Apply { { Put<Pattern> { clip->second.patternId, std::move(pattern), PutMode::replace } } };
            }
        }
    }, edit);
}
}
