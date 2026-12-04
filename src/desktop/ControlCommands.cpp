#include "ControlCommands.h"

#include "DesktopController.h"
#include "Timeline.h"
#include "project/ProjectJson.h"

namespace ayotbi::desktop {
namespace {

using Json = nlohmann::json;
using namespace project;

std::string newId() { return juce::Uuid().toString().toStdString(); }

Json failure(std::string code, std::string message)
{
    return { { "ok", false }, { "code", std::move(code) }, { "message", std::move(message) } };
}

Json editResult(const EditResult& result)
{
    return { { "ok", result.accepted }, { "revision", std::to_string(result.revision) },
        { "changedPaths", result.changedPaths }, { "errors", control::issuesJson(result.errors) } };
}

Json editError(const ValidationIssues& errors, Revision revision)
{
    return editResult(EditResult { false, revision, {}, errors });
}

EditRequest requestFor(const Json& params, EditAction action)
{
    if (params.at("commandVersion") != 1) throw std::invalid_argument("Unsupported edit command version");
    const auto requestId = params.at("requestId").get<Id>();
    if (!isObjectId(requestId) || requestId.size() > 128) throw std::invalid_argument("Invalid edit request ID");

    return { requestId, params.at("generation").get<Id>(), control::decimalUnsigned(params.at("baseRevision")), std::move(action), 1, {} };
}

Json commandCatalogue()
{
    auto commands = control::editCommands();
    commands.push_back({ { "name", "workspace.select_track" }, { "description", "Select an arrangement track" },
        { "effect", "workspace" }, { "undo", "none" }, { "externalEffects", false },
        { "conditions", Json::array({ "active_project", "session_available" }) },
        { "inputSchema", { { "type", "object" }, { "properties", { { "trackId", { { "type", "string" } } } } },
            { "required", Json::array({ "trackId" }) }, { "additionalProperties", false } } } });
    return commands;
}

void encodeTimeValues(Json& value)
{
    if (value.is_object()) {
        for (auto& [key, field] : value.items()) {
            if (field.is_number_integer() && (key.ends_with("Ticks") || key.ends_with("Samples"))) {
                field = field.dump();
            } else if (key != "parameters" && key != "parameterOverrides") {
                encodeTimeValues(field);
            }
        }
    } else if (value.is_array()) {
        for (auto& field : value) encodeTimeValues(field);
    }
}

Json projectContext(const Project& project)
{
    const auto serialised = writeProjectJson(project);
    auto document = Json::parse(std::get<std::string>(serialised));
    for (const auto* key : { "markers", "takeGroups" })
        if (!document.contains(key)) document[key] = Json::object();
    encodeTimeValues(document);
    return document;
}

Json previewChanges(const EditPreview& preview, bool& truncated)
{
    auto changes = Json::array();
    if (preview.changedPaths.empty()) return changes;

    const auto before = projectContext(*preview.source.project);
    const auto after = projectContext(*preview.candidate);
    std::size_t bytes = 0;
    for (const auto& path : preview.changedPaths) {
        const Json::json_pointer pointer("/" + path);
        auto change = Json { { "path", path }, { "before", before.contains(pointer) ? before.at(pointer) : Json() },
            { "after", after.contains(pointer) ? after.at(pointer) : Json() } };
        bytes += change.dump().size();
        if (bytes > 256 * 1024 || changes.size() == 64) {
            truncated = true;
            break;
        }

        changes.push_back(std::move(change));
    }
    return changes;
}

}

ControlCommands::ControlCommands(DesktopController& controller, Timeline& timeline)
    : controller_(controller), timeline_(timeline)
{
}

Json ControlCommands::assistantContext() const
{
    return context({ { "section", "assistant" } });
}

Json ControlCommands::context(const Json& params) const
{
    const auto source = controller_.snapshot();
    Json status { { "projectId", source.project->id }, { "generation", source.generation },
        { "revision", std::to_string(source.revision) }, { "commandVersion", 1 }, { "name", source.project->name },
        { "ticksPerQuarter", source.project->ticksPerQuarter }, { "playing", controller_.playing() },
        { "positionSeconds", controller_.positionSeconds() }, { "audioDeviceOpen", controller_.audioDeviceOpen() },
        { "busy", controller_.busy() }, { "dirty", controller_.dirty() }, { "recording", controller_.recording() },
        { "canUndo", controller_.canUndo() }, { "canRedo", controller_.canRedo() } };

    status["status"] = controller_.status().toStdString();
    status["inputActive"] = controller_.inputActive();
    status["previewing"] = controller_.previewing();
    status["renderListening"] = controller_.renderListening();
    status["selectedTrackId"] = timeline_.selectedTrack();
    status["selectedClipIds"] = timeline_.selectedClips();
    status["pixelsPerSecond"] = timeline_.zoom();
    if (const auto loop = controller_.playbackLoop())
        status["loop"] = { { "beginTicks", std::to_string(loop->begin.value) }, { "endTicks", std::to_string(loop->end.value) },
            { "enabled", loop->enabled }, { "punch", controller_.punchRange().has_value() } };

    const auto section = params.value("section", std::string("summary"));
    if (section == "summary") return status;

    if (section == "pluginCatalogue") {
        status["data"] = Json::array();
        for (const auto& descriptions : { controller_.instruments(), controller_.effects() })
            for (const auto& description : descriptions)
                status["data"].push_back({ { "identity", plugins::pluginIdentity(description) },
                    { "name", description.name.toStdString() }, { "isInstrument", description.isInstrument } });
        return status;
    }
    if (section == "pluginParameters") {
        const auto plugin = params.at("pluginId").get<Id>();
        if (!source.project->plugins.contains(plugin)) return failure("missing_object", "Unknown plug-in ID");

        status["data"] = Json::array();
        for (const auto& [id, name] : controller_.pluginParameters(plugin)) {
            const auto value = controller_.pluginParameterValue(plugin, id);
            if (value) status["data"].push_back({ { "id", id }, { "name", name.toStdString() }, { "value", *value } });
        }
        return status;
    }

    if (section == "devices") {
        status["audio"] = Json::array();
        for (const auto& device : controller_.audioDeviceChoices()) {
            auto inputs = Json::array();
            auto outputs = Json::array();
            for (const auto& name : device.inputs) inputs.push_back(name.toStdString());
            for (const auto& name : device.outputs) outputs.push_back(name.toStdString());
            status["audio"].push_back({ { "type", device.type.toStdString() }, { "inputs", inputs }, { "outputs", outputs } });
        }
        status["midi"] = Json::array();
        for (const auto& device : controller_.midiDeviceChoices())
            status["midi"].push_back({ { "id", device.id.toStdString() }, { "name", device.name.toStdString() } });
        return status;
    }

    if (section == "assistant") {
        auto tracks = Json::object();
        for (const auto& [id, track] : source.project->tracks)
            tracks[id] = { { "name", track.name }, { "gainDb", track.gainDb }, { "muted", track.muted }, { "solo", track.solo } };

        auto clips = Json::object();
        for (const auto& [id, clip] : source.project->audioClips)
            clips[id] = { { "trackId", clip.trackId }, { "gainDb", clip.gainDb }, { "positionTicks", std::to_string(clip.position.value) } };

        status["data"] = { { "tracks", std::move(tracks) }, { "audioClips", std::move(clips) } };
        return status;
    }

    auto document = projectContext(*source.project);
    if (section == "project") {
        status["data"] = std::move(document);
    } else {
        if (!document.contains(section)) throw std::invalid_argument("Unknown context section");
        status["data"] = std::move(document.at(section));
    }
    return status;
}

Json ControlCommands::preview(const Json& params)
{
    const auto source = controller_.snapshot();
    auto request = requestFor(params, Apply {});
    const auto prepare = params.value("prepare", true);
    if (request.generation != source.generation) return failure("wrong_generation", "Project activation changed");
    if (preparedGeneration_ != source.generation) {
        prepared_.clear();
        completedTickets_.clear();
        preparedGeneration_ = source.generation;
    }

    if (const auto existing = prepared_.find(request.requestId); existing != prepared_.end()) {
        if (existing->second.intent != params) return failure("request_id_conflict", "Request ID was used for a different edit");
        request = existing->second.request;
    } else {
        if (controller_.editResult(request.generation, request.requestId))
            return failure("request_id_conflict", "Request ID already belongs to an executed edit");
        if (request.baseRevision != source.revision)
            return failure("stale_revision", "Project changed before preview");
        if (prepare && prepared_.size() >= 128) {
            std::erase_if(prepared_, [&](const auto& edit) { return edit.second.request.baseRevision != source.revision; });
            if (prepared_.size() >= 128) return failure("preview_capacity", "Too many prepared edits at this revision");
        }

        const auto instruments = controller_.instruments();
        const auto effects = controller_.effects();
        const auto matches = [](const auto& descriptions, const auto& identity) {
            return std::ranges::any_of(descriptions, [&](const auto& description) {
                return plugins::pluginIdentity(description) == identity
                    || tracktion::engine::createIdentifierString(description).toStdString() == identity;
            });
        };
        const control::EditServices services { newId,
            [&](const std::string& identity) -> std::optional<bool> {
                if (matches(instruments, identity)) return true;
                if (matches(effects, identity)) return false;
                return std::nullopt;
            },
            [this](const Id& plugin, const std::string& parameter) {
                return controller_.pluginParameterValue(plugin, parameter).has_value();
            } };
        auto planned = control::planEdits(source, params.at("commands"), services);
        if (const auto* errors = std::get_if<ValidationIssues>(&planned)) return editError(*errors, source.revision);
        request.action = std::get<Apply>(std::move(planned));
    }

    const auto checked = controller_.previewEdit(request);
    if (const auto* errors = std::get_if<ValidationIssues>(&checked)) return editError(*errors, source.revision);

    const auto& preview = std::get<EditPreview>(checked);
    bool truncated = false;
    auto changes = previewChanges(preview, truncated);
    Json response { { "ok", true }, { "changedPaths", preview.changedPaths }, { "changes", std::move(changes) },
        { "changesTruncated", truncated } };
    if (prepare) {
        const auto [found, inserted] = prepared_.try_emplace(request.requestId, PreparedEdit { params, request, newId() });
        (void)inserted;
        response["prepared"] = { { "generation", request.generation }, { "requestId", request.requestId }, { "ticket", found->second.ticket } };
    }
    return response;
}

Json ControlCommands::apply(const Json& params)
{
    const auto generation = params.at("generation").get<Id>();
    if (controller_.snapshot().generation != generation) return failure("wrong_generation", "Project activation changed");

    const auto id = params.at("requestId").get<Id>();
    if (preparedGeneration_ != generation) return failure("preview_required", "Prepare this edit in the current app session");

    Json result;
    if (const auto complete = completedTickets_.find(id); complete != completedTickets_.end()) {
        if (params.at("ticket") != complete->second) return failure("request_id_conflict", "Ticket belongs to a different edit");
        const auto recorded = controller_.editResult(generation, id);
        if (!recorded) return failure("outcome_unknown", "The edit result is unavailable");
        result = editResult(*recorded);
    } else {
        const auto found = prepared_.find(id);
        if (found == prepared_.end() || params.at("ticket") != found->second.ticket)
            return failure("preview_required", "Prepare this edit in the current app session before applying");

        result = editResult(controller_.executeEdit(found->second.request));
        if (controller_.editResult(generation, id)) {
            completedTickets_.emplace(id, std::move(found->second.ticket));
            prepared_.erase(found);
        }
    }

    result["requestId"] = id;
    result["generation"] = generation;
    return result;
}

Json ControlCommands::history(const Json& params, EditAction action)
{
    const auto request = requestFor(params, std::move(action));
    auto result = editResult(controller_.executeEdit(request));
    result["requestId"] = request.requestId;
    result["generation"] = request.generation;
    return result;
}

Json ControlCommands::dispatch(std::string_view method, const Json& params)
{
    if (method == "commands.list") return commandCatalogue();
    if (method == "context.get") return context(params);
    if (method == "edit.preview") return preview(params);
    if (method == "edit.apply") return apply(params);
    if (method == "edit.undo") return history(params, Undo {});
    if (method == "edit.redo") return history(params, Redo {});
    if (method == "edit.result") {
        const auto generation = params.at("generation").get<Id>();
        const auto requestId = params.at("requestId").get<Id>();
        const auto result = controller_.editResult(generation, requestId);
        if (!result) return failure("outcome_unknown", "No result is available in this activation");

        auto recorded = editResult(*result);
        recorded["generation"] = generation;
        recorded["requestId"] = requestId;
        return recorded;
    }
    if (method == "operation.invoke" && params.at("name") == "workspace.select_track") {
        const auto source = controller_.snapshot();
        const auto request = requestFor(params, Apply {});
        if (request.generation != source.generation || request.baseRevision != source.revision)
            return failure("stale_selection", "The song changed before the track was selected");

        const auto& args = params.at("args");
        if (!args.is_object() || args.size() != 1 || !args.contains("trackId"))
            return failure("invalid_arguments", "Expected a single trackId parameter");

        const auto track = args.at("trackId").get<Id>();
        if (!source.project->tracks.contains(track)) return failure("missing_object", "Unknown track ID");

        timeline_.selectTrack(track);
        return { { "ok", true }, { "selectedTrackId", timeline_.selectedTrack() } };
    }

    return failure("unknown_method", std::string(method));
}

}
