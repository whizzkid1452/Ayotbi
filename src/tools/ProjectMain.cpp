#include "project/ProjectDiff.h"
#include "project/MusicDiff.h"
#include "project/ProjectJson.h"
#include "storage/FileIO.h"
#include "version/VersionFormat.h"

#include <nlohmann/json.hpp>
#include <picosha2.h>
#include <iostream>
#include <map>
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

Json versionManifest(const Project& project)
{
    std::map<std::string, std::string> media;
    for (const auto& [digest, asset] : project.assets) {
        (void) asset;
        media.emplace("assets/" + digest + ".wav", digest);
    }
    for (const auto& [id, plugin] : project.plugins) {
        (void) id;
        if (!plugin.stateHash)
            return { { "command", "version-manifest" }, { "ok", false }, { "code", "plugin_snapshot_required" } };
        media.emplace("plugin-states/" + *plugin.stateHash + ".bin", *plugin.stateHash);
    }

    const auto written = writeProjectJson(project);
    if (!std::holds_alternative<std::string>(written))
        return { { "command", "version-manifest" }, { "ok", false }, { "code", "invalid_project" } };

    return { { "command", "version-manifest" }, { "ok", true }, { "projectId", project.id },
        { "sourceHash", picosha2::hash256_hex_string(std::get<std::string>(written)) },
        { "media", media }, { "metadata", { { ".gitattributes", ayotbi::version::detail::attributes },
            { ".gitignore", ayotbi::version::detail::ignores } } } };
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

std::vector<MergeResolution> readResolutions(const std::filesystem::path& file)
{
    const auto request = ayotbi::project::detail::parseCheckedJson(ayotbi::storage::detail::readText(file, 1024 * 1024));
    if (!request.is_object() || request.size() != 1 || !request.contains("resolutions") || !request.at("resolutions").is_array())
        throw std::invalid_argument("Expected a resolutions array");

    std::vector<MergeResolution> resolutions;
    for (const auto& entry : request.at("resolutions")) {
        if (!entry.is_object() || entry.size() != 2 || !entry.contains("path") || entry.contains("side") == entry.contains("order"))
            throw std::invalid_argument("Each resolution needs a path and exactly one side or order");

        const auto path = entry.at("path").get<std::string>();
        if (entry.contains("order")) {
            resolutions.push_back({ path, entry.at("order").get<std::vector<Id>>() });
            continue;
        }
        const auto side = entry.at("side").get<std::string>();
        if (side == "base") resolutions.push_back({ path, MergeSide::base });
        else if (side == "left") resolutions.push_back({ path, MergeSide::left });
        else if (side == "right") resolutions.push_back({ path, MergeSide::right });
        else throw std::invalid_argument("Resolution side must be base, left or right");
    }
    return resolutions;
}

Json mergeValue(const MergeValue& value)
{
    return { { "path", value.path }, { "base", optionalValue(value.baseJson) }, { "left", optionalValue(value.leftJson) }, { "right", optionalValue(value.rightJson) } };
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
    const int expected = (command == "validate" || command == "version-manifest") ? 3 : (command == "diff" || command == "music-diff") ? 4 : command == "merge" ? 5 : 0;
    if (expected == 0 || (argc != expected && !(command == "merge" && argc == expected + 1)))
        return output({ { "ok", false }, { "code", "usage" },
                        { "message", "Usage: ayotbi-project validate/version-manifest <file> | diff/music-diff <before> <after> | merge <base> <left> <right> [resolutions.json]" } }, 2);
    try {
        std::vector<Project> projects;
        for (int i = 2; i < expected; ++i) {
            auto result = readProjectJson(ayotbi::storage::detail::readText(argv[i]));
            if (const auto* issues = std::get_if<ValidationIssues>(&result))
                return output({ { "command", command }, { "ok", false }, { "input", i - 2 }, { "issues", issuesJson(*issues) } }, 1);
            projects.push_back(std::get<Project>(std::move(result)));
        }
        if (command == "validate")
            return output({ { "command", command }, { "ok", true }, { "projectId", projects[0].id }, { "issues", Json::array() } }, 0);
        if (command == "version-manifest") {
            auto manifest = versionManifest(projects[0]);
            const int status = manifest.at("ok").get<bool>() ? 0 : 1;
            return output(std::move(manifest), status);
        }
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
        std::vector<MergeResolution> resolutions;
        if (argc > expected) {
            try { resolutions = readResolutions(argv[expected]); }
            catch (const std::exception& error) {
                return output({ { "command", command }, { "ok", false }, { "code", "invalid_resolution" }, { "message", error.what() } }, 2);
            }
        }
        auto result = mergeProjects(projects[0], projects[1], projects[2], resolutions);
        auto conflicts = Json::array();
        for (const auto& conflict : result.conflicts) {
            auto entry = mergeValue(conflict);
            entry["reason"] = conflict.reason;
            entry["related"] = Json::array();
            for (const auto& related : conflict.related) entry["related"].push_back(mergeValue(related));
            entry["requiredOrder"] = conflict.requiredOrder;
            conflicts.push_back(std::move(entry));
        }
        Json response { { "command", command }, { "ok", result.project.has_value() }, { "conflicts", conflicts }, { "issues", issuesJson(result.issues) } };
        if (result.project) response["project"] = Json::parse(std::get<std::string>(writeProjectJson(*result.project)));
        return output(response, result.project ? 0 : 1);
    } catch (const std::exception& error) {
        return output({ { "command", command }, { "ok", false }, { "code", "io_error" }, { "message", error.what() } }, 2);
    }
}
