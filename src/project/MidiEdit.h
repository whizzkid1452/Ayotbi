#pragma once
#include "Editor.h"

namespace ayotbi::project {
struct CreateMidiClip { Id clipId, patternId, trackId; Ticks position, length; };
struct AddMidiNote { Id clipId, noteId; Note note; };
struct ReplaceMidiNotes { Id clipId; std::map<Id, Note> notes; };
struct EraseMidiNotes { Id clipId; std::vector<Id> noteIds; };
struct QuantizeMidiNotes { Id clipId; std::vector<Id> noteIds; Ticks grid; };
using MidiEdit = std::variant<CreateMidiClip, AddMidiNote, ReplaceMidiNotes, EraseMidiNotes, QuantizeMidiNotes>;
using MidiEditResult = std::variant<Apply, ValidationIssues>;
[[nodiscard]] bool validMidiNote(const Note&, Ticks patternLength);
[[nodiscard]] MidiEditResult planMidiEdit(const Project&, const MidiEdit&);
}
