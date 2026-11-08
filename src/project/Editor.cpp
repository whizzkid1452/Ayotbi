#include "Editor.h"
#include "ProjectJson.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <bit>
#include <limits>
#include <stdexcept>
#include <type_traits>

namespace ayotbi::project {
namespace {
using Json = nlohmann::json;

bool validRequestId(const Id& id)
{
    return !id.empty() && id.size() <= 128 && std::all_of(id.begin(), id.end(), [](unsigned char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-';
    });
}

// Encode floating bits before dumping: NaN, infinity and negative zero must not
// collapse to null or each other when comparing repeated request payloads.
void encodeFloatBits(Json& value)
{
    if (value.is_number_float()) value = Json { { "float64", std::to_string(std::bit_cast<std::uint64_t>(value.get<double>())) } };
    else if (value.is_structured()) for (auto& child : value) encodeFloatBits(child);
}

Json commandJson(const Command& command)
{
    return std::visit([&](const auto& c) {
        using T = std::decay_t<decltype(c)>;
        Json j { { "type", command.index() } };
        if constexpr (std::is_same_v<T, SetSettings>) {
            j["value"] = { { "name", c.name }, { "ticksPerQuarter", c.ticksPerQuarter },
                           { "sampleRateHz", c.sampleRateHz }, { "masterGainDb", c.masterGainDb } };
        } else if constexpr (std::is_same_v<T, SetTrackOrder>) {
            j["value"] = c.ids;
        } else if constexpr (std::is_same_v<T, SetTimeMap>) {
            j["value"] = { { "tempo", c.tempo }, { "meters", c.meters } };
        } else {
            j["id"] = c.id;
            if constexpr (requires { c.value; }) {
                j["value"] = c.value;
                j["mode"] = static_cast<int>(c.mode);
                // Preserve even invalid enum values in the request identity.
                if constexpr (requires { c.value.kind; }) j["enum"] = static_cast<int>(c.value.kind);
                if constexpr (requires { c.value.format; }) j["enum"] = static_cast<int>(c.value.format);
                if constexpr (requires { c.value.target; }) j["enum"] = static_cast<int>(c.value.target);
            }
        }
        return j;
    }, command);
}

std::string fingerprint(const EditRequest& request)
{
    Json j { { "version", request.commandVersion }, { "baseRevision", request.baseRevision },
             { "generation", request.generation }, { "action", request.action.index() } };
    if (request.undoGroup) j["undoGroup"] = *request.undoGroup;
    if (const auto* apply = std::get_if<Apply>(&request.action)) {
        j["commands"] = Json::array();
        for (const auto& command : apply->commands) j["commands"].push_back(commandJson(command));
    }
    encodeFloatBits(j);
    return j.dump();
}

template <typename T>
auto& objects(Project& p)
{
    if constexpr (std::is_same_v<T, Track>) return p.tracks;
    else if constexpr (std::is_same_v<T, AudioAsset>) return p.assets;
    else if constexpr (std::is_same_v<T, AudioClip>) return p.audioClips;
    else if constexpr (std::is_same_v<T, Pattern>) return p.patterns;
    else if constexpr (std::is_same_v<T, MidiClip>) return p.midiClips;
    else if constexpr (std::is_same_v<T, Plugin>) return p.plugins;
    else if constexpr (std::is_same_v<T, Route>) return p.routes;
    else if constexpr (std::is_same_v<T, AutomationLane>) return p.automation;
}

std::optional<ValidationIssue> applyCommand(Project& p, const SetSettings& c)
{
    p.name = c.name; p.ticksPerQuarter = c.ticksPerQuarter;
    p.sampleRateHz = c.sampleRateHz; p.masterGainDb = c.masterGainDb;
    return std::nullopt;
}
std::optional<ValidationIssue> applyCommand(Project& p, const SetTrackOrder& c)
{
    p.trackOrder = c.ids;
    return std::nullopt;
}
std::optional<ValidationIssue> applyCommand(Project& p, const SetTimeMap& c)
{
    p.tempoMap = c.tempo; p.timeSignatures = c.meters;
    return std::nullopt;
}
template <typename T>
std::optional<ValidationIssue> applyCommand(Project& p, const Put<T>& c)
{
    if (c.mode != PutMode::create && c.mode != PutMode::replace)
        return ValidationIssue { c.id, "invalid_mode", "Unknown put mode" };
    auto& values = objects<T>(p);
    const auto exists = values.contains(c.id);
    if (c.mode == PutMode::create && exists)
        return ValidationIssue { c.id, "already_exists", "Create requires a new object ID" };
    if (c.mode == PutMode::replace && !exists)
        return ValidationIssue { c.id, "missing_object", "Replace requires an existing object ID" };
    values.insert_or_assign(c.id, c.value);
    return std::nullopt;
}
template <typename T>
std::optional<ValidationIssue> applyCommand(Project& p, const Erase<T>& c)
{
    if (objects<T>(p).erase(c.id) != 1)
        return ValidationIssue { c.id, "missing_object", "Erase requires an existing object ID" };
    return std::nullopt;
}

template <typename T>
void changedObjects(std::vector<std::string>& changes, const std::string& collection, const T& before, const T& after)
{
    for (const auto& [id, value] : before) {
        const auto found = after.find(id);
        if (found == after.end() || found->second != value) changes.push_back(collection + "/" + id);
    }
    for (const auto& [id, value] : after) {
        (void)value;
        if (!before.contains(id)) changes.push_back(collection + "/" + id);
    }
}

std::vector<std::string> changedPaths(const Project& before, const Project& after)
{
    std::vector<std::string> changes;
    if (before.name != after.name) changes.push_back("name");
    if (before.ticksPerQuarter != after.ticksPerQuarter) changes.push_back("ticksPerQuarter");
    if (before.sampleRateHz != after.sampleRateHz) changes.push_back("sampleRateHz");
    if (before.masterGainDb != after.masterGainDb) changes.push_back("masterGainDb");
    if (before.trackOrder != after.trackOrder) changes.push_back("trackOrder");
    if (before.tempoMap != after.tempoMap) changes.push_back("tempoMap");
    if (before.timeSignatures != after.timeSignatures) changes.push_back("timeSignatures");
    changedObjects(changes, "tracks", before.tracks, after.tracks);
    changedObjects(changes, "assets", before.assets, after.assets);
    changedObjects(changes, "audioClips", before.audioClips, after.audioClips);
    changedObjects(changes, "patterns", before.patterns, after.patterns);
    changedObjects(changes, "midiClips", before.midiClips, after.midiClips);
    changedObjects(changes, "plugins", before.plugins, after.plugins);
    changedObjects(changes, "routes", before.routes, after.routes);
    changedObjects(changes, "automation", before.automation, after.automation);
    std::sort(changes.begin(), changes.end());
    return changes;
}
}

Editor::Editor(Project project, Id generation, std::size_t undoLimit, std::size_t requestLimit)
    : generation_(std::move(generation)), undoLimit_(undoLimit), requestLimit_(requestLimit)
{
    if (!validRequestId(generation_) || undoLimit_ == 0 || requestLimit_ == 0
        || undoLimit_ == std::numeric_limits<std::size_t>::max())
        throw std::invalid_argument("Editor requires a generation and positive bounded limits");
    if (std::holds_alternative<ValidationIssues>(writeProjectJson(project)))
        throw std::invalid_argument("Editor requires a valid serializable project");
    history_.push_back(std::make_shared<const Project>(std::move(project)));
}

ProjectSnapshot Editor::snapshot() const { return { history_[cursor_], generation_, revision_ }; }
bool Editor::canUndo() const { return cursor_ != 0; }
bool Editor::canRedo() const { return cursor_ + 1 < history_.size(); }

Editor Editor::checkpointed(Id newGeneration) const
{
    if (newGeneration == generation_) throw std::invalid_argument("Checkpoint requires a fresh generation");
    Editor result(*history_[cursor_], std::move(newGeneration), undoLimit_, requestLimit_);
    result.history_ = history_; result.cursor_ = cursor_; result.undoGroup_ = undoGroup_;
    return result;
}

EditResult Editor::execute(const EditRequest& request, const SnapshotValidator& prepare)
{
    const auto reject = [&](std::string code, std::string message) {
        return EditResult { false, revision_, {}, { { "request", std::move(code), std::move(message) } } };
    };
    if (!validRequestId(request.requestId)) return reject("invalid_request_id", "Request ID must contain 1-128 ASCII ID characters");
    if (request.generation != generation_) return reject("wrong_generation", "Request belongs to a different project activation");
    if (request.commandVersion != 1) return reject("unsupported_command_version", "Only command version 1 is supported");
    if (request.undoGroup && (!validRequestId(*request.undoGroup) || !std::holds_alternative<Apply>(request.action)))
        return reject("invalid_undo_group", "Undo groups require a valid ID and an Apply action");
    if (const auto* apply = std::get_if<Apply>(&request.action); apply && apply->commands.size() > 4096)
        return reject("too_many_commands", "A transaction may contain at most 4096 commands");
    std::string identity;
    try { identity = fingerprint(request); }
    catch (const Json::exception&) { return reject("invalid_payload", "Request contains invalid UTF-8 or JSON values"); }
    if (const auto cached = requests_.find(request.requestId); cached != requests_.end()) {
        if (cached->second.fingerprint != identity) return reject("request_id_conflict", "Request ID was used for different content");
        return cached->second.result;
    }
    if (requests_.size() >= requestLimit_)
        return reject("request_capacity", "Request ledger is full; persist and activate a new generation before continuing");

    EditResult result;
    auto nextHistory = history_;
    auto nextCursor = cursor_;
    auto nextUndoGroup = undoGroup_;
    auto target = history_[cursor_];
    if (request.baseRevision != revision_) {
        result = reject("stale_revision", "Request base revision differs from the active revision");
    } else if (const auto* apply = std::get_if<Apply>(&request.action)) {
        Project candidate = *target;
        for (std::size_t i = 0; i < apply->commands.size(); ++i) {
            auto issue = std::visit([&](const auto& command) { return applyCommand(candidate, command); }, apply->commands[i]);
            if (issue) {
                issue->path = "commands/" + std::to_string(i) + "/" + issue->path;
                result.errors.push_back(std::move(*issue));
                break;
            }
        }
        if (result.errors.empty()) {
            auto serialised = writeProjectJson(candidate);
            if (auto* errors = std::get_if<ValidationIssues>(&serialised)) result.errors = std::move(*errors);
        }
        if (result.errors.empty()) {
            result.accepted = true;
            if (candidate != *target) target = std::make_shared<const Project>(std::move(candidate));
        }
    } else if (std::holds_alternative<Undo>(request.action)) {
        if (!canUndo()) result = reject("nothing_to_undo", "Undo history is empty");
        else { target = history_[--nextCursor]; result.accepted = true; }
    } else {
        if (!canRedo()) result = reject("nothing_to_redo", "Redo history is empty");
        else { target = history_[++nextCursor]; result.accepted = true; }
    }
    result.revision = revision_;
    if (result.accepted) {
        result.changedPaths = changedPaths(*history_[cursor_], *target);
        if (!result.changedPaths.empty()) {
            if (revision_ == std::numeric_limits<Revision>::max()) {
                result = reject("revision_exhausted", "Activate a new generation before continuing");
            } else {
                result.revision = revision_ + 1;
                if (std::holds_alternative<Apply>(request.action)) {
                    const bool join = request.undoGroup && request.undoGroup == undoGroup_ && cursor_ > 0 && cursor_ + 1 == history_.size();
                    nextHistory.erase(nextHistory.begin() + static_cast<std::ptrdiff_t>(cursor_ + 1), nextHistory.end());
                    if (join) nextHistory.back() = std::move(target);
                    else nextHistory.push_back(std::move(target));
                    if (nextHistory.size() > undoLimit_ + 1) nextHistory.erase(nextHistory.begin());
                    nextCursor = nextHistory.size() - 1;
                    nextUndoGroup = request.undoGroup;
                } else nextUndoGroup.reset();
            }
        }
    }
    if (result.accepted && !result.changedPaths.empty() && prepare) {
        auto issues = prepare({ nextHistory[nextCursor], generation_, result.revision });
        if (!issues.empty()) result = { false, revision_, {}, std::move(issues) };
    }
    // Allocate the result ledger before committing state. No throwing work follows.
    requests_.emplace(request.requestId, CachedRequest { std::move(identity), result });
    if (result.accepted && !result.changedPaths.empty()) {
        history_.swap(nextHistory);
        cursor_ = nextCursor;
        revision_ = result.revision;
        undoGroup_.swap(nextUndoGroup);
    }
    return result;
}

std::set<std::string> Editor::referencedContent() const
{
    std::set<std::string> references;
    for (const auto& state : history_) {
        for (const auto& [hash, asset] : state->assets) { (void)asset; references.insert(hash); }
        for (const auto& [id, plugin] : state->plugins) {
            (void)id;
            if (plugin.stateHash) references.insert(*plugin.stateHash);
        }
    }
    return references;
}

}
