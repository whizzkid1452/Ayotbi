#pragma once
#include "Editor.h"
#include "MidiQuantize.h"

namespace ayotbi::project {
struct CreateMidiClip { Id clipId, patternId, trackId; Ticks position, length; };
struct MoveMidiClip { Id clipId, trackId; Ticks position; };
struct TrimMidiClip {
    Id clipId;
    Ticks position, sourceOffset, length;
    std::optional<ClipLoop<Ticks>> loop {};
};
struct SplitMidiClip { Id clipId, rightClipId, leftPatternId, rightPatternId; Ticks position; };
struct DeleteMidiClip { Id clipId; };
struct AddMidiNote { Id clipId, noteId; Note note; };
struct AddMidiNotes { Id clipId; std::map<Id, Note> notes; };
struct ReplaceMidiNotes { Id clipId; std::map<Id, Note> notes; };
struct EraseMidiNotes { Id clipId; std::vector<Id> noteIds; };
struct QuantizeMidiNotes { Id clipId; std::vector<Id> noteIds; Ticks grid; MidiQuantizeOptions options {}; };
struct SetMidiControl { Id clipId, eventId; MidiControl control; PutMode mode; };
struct EraseMidiControl { Id clipId, eventId; };
using MidiEdit = std::variant<CreateMidiClip, MoveMidiClip, TrimMidiClip, SplitMidiClip, DeleteMidiClip, AddMidiNote, AddMidiNotes, ReplaceMidiNotes, EraseMidiNotes, QuantizeMidiNotes, SetMidiControl, EraseMidiControl>;
using MidiEditResult = std::variant<Apply, ValidationIssues>;

struct MidiCaptureOptions {
    Ticks inputGrid;
    std::optional<Id> overdubClip;
};

[[nodiscard]] MidiEditResult planMidiCapture(const Project&, Apply recording, const MidiCaptureOptions&);
[[nodiscard]] bool validMidiNote(const Note&, Ticks patternLength);
[[nodiscard]] std::vector<MidiControl> sliceMidiControls(const Pattern&, Ticks start, Ticks length);
[[nodiscard]] MidiEditResult planMidiEdit(const Project&, const MidiEdit&);
}
