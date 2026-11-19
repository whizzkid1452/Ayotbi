#pragma once

#include "ClipSelection.h"
#include "RenderPlan.h"

namespace ayotbi::project {

struct AudioConsolidation {
    Project renderProject;
    RenderPlan renderPlan;
    std::set<Id> selection;
    Id resultClip;
    Id track;
    Ticks position;
};

struct MidiConsolidation {
    Apply edit;
    Id resultClip;
};

using ConsolidationPlan = std::variant<MidiConsolidation, AudioConsolidation, ValidationIssues>;

[[nodiscard]] ConsolidationPlan planClipConsolidation(const Project&, const std::set<Id>&, const std::function<Id()>&);
[[nodiscard]] ClipEditPlan finishAudioConsolidation(const Project&, const AudioConsolidation&, const std::string& hash);

}
