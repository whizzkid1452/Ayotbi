#pragma once

#include "Editor.h"

#include <span>

namespace ayotbi::project {

struct ClipMove {
    Id clipId;
    Id trackId;
    Ticks position;
};

struct ClipTrackInsertion {
    std::optional<Id> beforeTrack;
    std::optional<Id> folder;
};

struct DroppedClips {
    Apply edit;
    std::map<Id, Id> copies;
};

struct ClipClipboard {
    std::shared_ptr<const Project> source;
    std::set<Id> ids;
    Ticks begin;
    Ticks end;
};

struct PastedClips {
    Apply edit;
    std::set<Id> ids;
};

struct ClipSourceOffset {
    enum class Unit { samples, ticks };
    Unit unit;
    std::int64_t current;
    std::int64_t maximum;
};
[[nodiscard]] std::optional<ClipSourceOffset> clipSourceOffset(const Project&, const Id&);

enum class MidiPasteMode { copyPattern, linkPattern };
using ClipEditPlan = std::variant<Apply, ValidationIssues>;
[[nodiscard]] ClipEditPlan planSlipClip(const Project&, const Id&, std::int64_t sourceOffset);
[[nodiscard]] ClipEditPlan planClipRepetition(const Project&, const Id&, int count);
[[nodiscard]] Apply planAddArrangementTrack(const Project&, TrackKind, const std::function<Id()>& newId);
// With an insertion, each move names its source track. All clips from that track
// are placed on the same newly created track.
[[nodiscard]] std::variant<DroppedClips, ValidationIssues> planDropClips(
    const Project&, std::span<const ClipMove>, std::optional<ClipTrackInsertion>, bool copy,
    const std::function<Id()>& newId);
[[nodiscard]] ClipEditPlan planMoveClips(const Project&, std::span<const ClipMove>);
[[nodiscard]] ClipEditPlan planDeleteClips(const Project&, const std::set<Id>&);
[[nodiscard]] std::variant<ClipClipboard, ValidationIssues> copyClips(
    const ProjectSnapshot&, const std::set<Id>&);
[[nodiscard]] std::variant<PastedClips, ValidationIssues> planPasteClips(
    const Project&, const ClipClipboard&, Ticks position, const std::function<Id()>& newId,
    MidiPasteMode = MidiPasteMode::copyPattern);

}
