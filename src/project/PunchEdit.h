#pragma once

#include "TakeEdit.h"
#include "ClipSelection.h"

namespace ayotbi::project {

struct PunchRange {
    Ticks begin, end;
    bool operator==(const PunchRange&) const = default;
};

[[nodiscard]] bool validPunchRange(const Project&, PunchRange);
[[nodiscard]] ClipEditPlan planPunchReplacement(const Project&, const Id& track, PunchRange, Apply capture,
    const std::function<Id()>& newId);
[[nodiscard]] std::variant<Apply, ValidationIssues> planPunchRecording(
    const Project&, const Id& track, PunchRange, Apply capture, const std::function<Id()>& newId);

}
