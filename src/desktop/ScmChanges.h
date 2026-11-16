#pragma once

#include "project/MusicDiff.h"

#include <juce_core/juce_core.h>

namespace ayotbi::desktop {

// One row of the source control change list. Like a changed file in VS Code, a row is one musical object;
// its child objects (notes, automation points, controller events) are folded into the parent row.
struct ChangeRow {
    project::MusicObject object;
    char letter = 'M';                   // A added, D deleted, M modified
    juce::String label, description, detail;
    std::vector<project::MusicChange> changes;
};

[[nodiscard]] std::vector<ChangeRow> summariseChanges(const std::vector<project::MusicChange>&, const project::Project& current);
[[nodiscard]] juce::String objectKindName(project::MusicObjectKind);

}
