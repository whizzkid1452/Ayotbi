#include "project/ProjectDiff.h"
#include "project/MusicDiff.h"
#include "storage/FileIO.h"

#include <nlohmann/json.hpp>
#include <iostream>
#include <stdexcept>

namespace {
using Json = nlohmann::json;
using namespace ayotbi::project;

Json issuesJson(const ValidationIssues& issues)
{
    auto array = Json::array();
    for (const auto& issue : issues) array.push_back({ { "path", issue.path }, { "code", issue.code }, { "message", issue.message } });
    return array;
}

Json optionalValue(const std::optional<std::string>& value)
{
    return { { "present", value.has_value() }, { "value", value ? Json::parse(*value) : Json(nullptr) } };
}

Json musicValue(const MusicValue& value)
{
    auto result = optionalValue(value.json);
    result["unit"] = value.unit == MusicUnit::none ? Json(nullptr) : Json(musicName(value.unit));
    result["context"] = nullptr;

    if (value.context) {
        const auto& context = *value.context;
        const auto optionalText = [](const std::optional<std::string>& text) { return text ? Json(*text) : Json(nullptr); };
        Json target = nullptr;
        if (context.automationTarget) {
            switch (*context.automationTarget) {
            case AutomationTarget::trackGain: target = "trackGain"; break;
            case AutomationTarget::trackPan: target = "trackPan"; break;
            case AutomationTarget::pluginParameter: target = "pluginParameter"; break;
            }
        }

        result["context"] = { { "trackIds", context.trackIds }, { "patternId", optionalText(context.patternId) },
            { "pluginId", optionalText(context.pluginId) }, { "assetHash", optionalText(context.assetHash) },
            { "parameterId", optionalText(context.parameterId) }, { "automationTarget", target },
            { "positionTicks", context.position ? Json(context.position->value) : Json(nullptr) } };
    }
    return result;
}

int output(Json result, int code)
{
    result["protocolVersion"] = 1;
    std::cout << result.dump(2) << '\n';
    return code;
}
}

int main(int argc, char* argv[])
{
    const std::string command = argc >= 2 ? argv[1] : "";
    const int expected = command == "validate" ? 3 : (command == "diff" || command == "music-diff") ? 4 : command == "merge" ? 5 : 0;
    if (expected == 0 || argc != expected)
        return output({ { "ok", false }, { "code", "usage" },
                        { "message", "Usage: ayotbi-project validate <file> | diff/music-diff <before> <after> | merge <base> <left> <right>" } }, 2);
    try {
        std::vector<Project> projects;
        for (int i = 2; i < argc; ++i) {
            auto result = readProjectJson(ayotbi::storage::detail::readText(argv[i]));
            if (const auto* issues = std::get_if<ValidationIssues>(&result))
                return output({ { "command", command }, { "ok", false }, { "input", i - 2 }, { "issues", issuesJson(*issues) } }, 1);
            projects.push_back(std::get<Project>(std::move(result)));
        }
        if (command == "validate")
            return output({ { "command", command }, { "ok", true }, { "projectId", projects[0].id }, { "issues", Json::array() } }, 0);
        if (command == "diff") {
            auto result = diffProjects(projects[0], projects[1]);
            if (const auto* issues = std::get_if<ValidationIssues>(&result))
                return output({ { "command", command }, { "ok", false }, { "issues", issuesJson(*issues) } }, 1);
            auto changes = Json::array();
            for (const auto& change : std::get<std::vector<Difference>>(result))
                changes.push_back({ { "path", change.path }, { "before", optionalValue(change.beforeJson) }, { "after", optionalValue(change.afterJson) } });
            return output({ { "command", command }, { "ok", true }, { "changes", changes } }, 0);
        }
        if (command == "music-diff") {
            auto result = diffMusicProjects(projects[0], projects[1]);
            if (const auto* issues = std::get_if<ValidationIssues>(&result))
                return output({ { "command", command }, { "ok", false }, { "issues", issuesJson(*issues) } }, 1);
            auto changes = Json::array();
            for (const auto& change : std::get<std::vector<MusicChange>>(result)) {
                changes.push_back({ { "object", { { "kind", musicName(change.object.kind) }, { "id", change.object.id },
                    { "parentId", change.object.parentId ? Json(*change.object.parentId) : Json(nullptr) } } },
                    { "property", change.property }, { "kind", musicName(change.kind) }, { "opaquePluginState", change.opaquePluginState },
                    { "before", musicValue(change.before) }, { "after", musicValue(change.after) } });
            }
            return output({ { "command", command }, { "ok", true }, { "projectId", projects[0].id }, { "changes", changes } }, 0);
        }
        auto result = mergeProjects(projects[0], projects[1], projects[2]);
        auto conflicts = Json::array();
        for (const auto& conflict : result.conflicts)
            conflicts.push_back({ { "path", conflict.path }, { "reason", conflict.reason }, { "base", optionalValue(conflict.baseJson) },
                                  { "left", optionalValue(conflict.leftJson) }, { "right", optionalValue(conflict.rightJson) } });
        Json response { { "command", command }, { "ok", result.project.has_value() }, { "conflicts", conflicts }, { "issues", issuesJson(result.issues) } };
        if (result.project) response["project"] = Json::parse(std::get<std::string>(writeProjectJson(*result.project)));
        return output(response, result.project ? 0 : 1);
    } catch (const std::exception& error) {
        return output({ { "command", command }, { "ok", false }, { "code", "io_error" }, { "message", error.what() } }, 2);
    }
}
