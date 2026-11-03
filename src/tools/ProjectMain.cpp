#include "project/ProjectDiff.h"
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
    const int expected = command == "validate" ? 3 : command == "diff" ? 4 : command == "merge" ? 5 : 0;
    if (expected == 0 || argc != expected)
        return output({ { "ok", false }, { "code", "usage" },
                        { "message", "Usage: ayotbi-project validate <file> | diff <before> <after> | merge <base> <left> <right>" } }, 2);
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
