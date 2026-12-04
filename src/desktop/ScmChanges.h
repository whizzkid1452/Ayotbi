#pragma once

#include "project/MusicDiff.h"
#include "project/Editor.h"

#include <juce_core/juce_core.h>
#include <nlohmann/json_fwd.hpp>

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
[[nodiscard]] nlohmann::json summariseCommitChanges(const std::vector<project::MusicChange>&, bool firstCommit);

// Edit commands that return one object (with its folded children) to the state recorded at HEAD.
// The editor validates the result; a revert that would leave dangling references is rejected there.
[[nodiscard]] project::Apply planDiscard(const project::Project& head, const project::Project& current, const project::MusicObject&);
// Edit commands that return the whole project to the state recorded at HEAD.
[[nodiscard]] project::Apply planDiscardAll(const project::Project& head, const project::Project& current);

}
