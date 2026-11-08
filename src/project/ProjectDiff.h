#pragma once

#include "Project.h"

namespace ayotbi::project {
struct Difference {
    std::string path; // RFC 6901 JSON Pointer; object and parameter keys are escaped.
    std::optional<std::string> beforeJson;
    std::optional<std::string> afterJson;
    bool operator==(const Difference&) const = default;
};

struct MergeValue {
    std::string path;
    std::optional<std::string> baseJson;
    std::optional<std::string> leftJson;
    std::optional<std::string> rightJson;
};

struct MergeConflict : MergeValue {
    std::string reason;
    std::vector<MergeValue> related;
    std::vector<Id> requiredOrder;
};

enum class MergeSide { base, left, right };

struct MergeResolution {
    std::string path;
    std::variant<MergeSide, std::vector<Id>> selection;
};

using ProjectDiffResult = std::variant<std::vector<Difference>, ValidationIssues>;

struct ProjectMergeResult {
    std::optional<Project> project;
    std::vector<MergeConflict> conflicts;
    ValidationIssues issues;
};

[[nodiscard]] ProjectDiffResult diffProjects(const Project& before, const Project& after);
[[nodiscard]] ProjectMergeResult mergeProjects(const Project& base, const Project& left, const Project& right,
    const std::vector<MergeResolution>& resolutions = {});
}
