#pragma once

#include "Editor.h"

namespace ayotbi::project {

struct TakeRange { Ticks begin, end; };
struct RecordedTakeSelection { Id track, take; std::optional<Id> group; };
struct CreateTakeGroup { Id groupId, primary; std::set<Id> clips; };
struct UseWholeTake { Id groupId, takeId; };
struct ReplaceCompRange { Id groupId; TakeSection section; };
struct DissolveTakeGroup { Id groupId; };

using TakeEdit = std::variant<CreateTakeGroup, UseWholeTake, ReplaceCompRange, DissolveTakeGroup>;
using TakeEditResult = std::variant<Apply, ValidationIssues>;

struct CompClips {
    std::map<Id, AudioClip> audio;
    std::map<Id, MidiClip> midi;
};

[[nodiscard]] std::optional<TakeRange> clipTickRange(const Project&, const AudioClip&);
[[nodiscard]] std::optional<TakeRange> clipTickRange(const Project&, const MidiClip&);
[[nodiscard]] std::optional<AudioClip> sliceClip(const Project&, const AudioClip&, TakeRange);
[[nodiscard]] std::optional<MidiClip> sliceClip(const Project&, const MidiClip&, TakeRange);
[[nodiscard]] std::optional<TakeRange> takeRange(const Project&, const TakeGroup&, const Id& takeId);
[[nodiscard]] bool validTakeSection(const Project&, const TakeGroup&, const TakeSection&);
[[nodiscard]] bool usedByTake(const Project&, const Id& patternId);
[[nodiscard]] bool isTakeObjectId(const Project&, const Id&);
[[nodiscard]] std::optional<RecordedTakeSelection> groupMidiCycle(Apply&, TakeRange, const Id& groupId);
[[nodiscard]] TakeEditResult planTakeEdit(const Project&, const TakeEdit&);
[[nodiscard]] std::vector<Id> linkedTakeGroups(const Project&, const Id& groupId);
[[nodiscard]] TakeEditResult planLinkedCompEdit(const Project&, const TakeEdit&);
[[nodiscard]] CompClips compileCompClips(const Project&);
[[nodiscard]] CompClips arrangementClips(const Project&);
[[nodiscard]] CompClips playbackClips(const Project&);

}
