#pragma once

#include "project/Editor.h"

#include <nlohmann/json.hpp>

namespace ayotbi::control {

struct EditServices {
    std::function<project::Id()> newId;
    std::function<std::optional<bool>(const std::string&)> isInstrument;
    std::function<bool(const project::Id&, const std::string&)> hasParameter;
};

[[nodiscard]] nlohmann::json editCommands();
[[nodiscard]] std::variant<project::Apply, project::ValidationIssues> planEdits(
    const project::ProjectSnapshot&, const nlohmann::json& commands, const EditServices&);
[[nodiscard]] std::uint64_t decimalUnsigned(const nlohmann::json&);
[[nodiscard]] nlohmann::json issuesJson(const project::ValidationIssues&);

}
