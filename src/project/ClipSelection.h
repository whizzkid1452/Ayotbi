#pragma once

#include "Editor.h"

#include <span>

namespace ayotbi::project {

struct ClipMove {
    Id clipId;
    Id trackId;
    Ticks position;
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

enum class MidiPasteMode { copyPattern, linkPattern };
using ClipEditPlan = std::variant<Apply, ValidationIssues>;
[[nodiscard]] ClipEditPlan planClipRepetition(const Project&, const Id&, int count);
[[nodiscard]] ClipEditPlan planMoveClips(const Project&, std::span<const ClipMove>);
[[nodiscard]] ClipEditPlan planDeleteClips(const Project&, const std::set<Id>&);
[[nodiscard]] std::variant<ClipClipboard, ValidationIssues> copyClips(
    const ProjectSnapshot&, const std::set<Id>&);
[[nodiscard]] std::variant<PastedClips, ValidationIssues> planPasteClips(
    const Project&, const ClipClipboard&, Ticks position, const std::function<Id()>& newId,
    MidiPasteMode = MidiPasteMode::copyPattern);

}
