#pragma once

#include "Project.h"

namespace ayotbi::project {
struct Difference {
    std::string path; // RFC 6901 JSON Pointer; object and parameter keys are escaped.
    std::optional<std::string> beforeJson;
    std::optional<std::string> afterJson;
    bool operator==(const Difference&) const = default;
};
struct MergeConflict {
    std::string path;
    std::string reason;
    std::optional<std::string> baseJson;
    std::optional<std::string> leftJson;
    std::optional<std::string> rightJson;
};
using ProjectDiffResult = std::variant<std::vector<Difference>, ValidationIssues>;
struct ProjectMergeResult {
    std::optional<Project> project;
    std::vector<MergeConflict> conflicts;
    ValidationIssues issues;
};
[[nodiscard]] ProjectDiffResult diffProjects(const Project& before, const Project& after);
[[nodiscard]] ProjectMergeResult mergeProjects(const Project& base, const Project& left, const Project& right);
}
