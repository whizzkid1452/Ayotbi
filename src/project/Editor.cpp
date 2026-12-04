#include "Editor.h"
#include "ProjectJson.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <bit>
#include <limits>
#include <set>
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

std::optional<ValidationIssue> validateRequest(const EditRequest& request, const Id& generation)
{
    if (!validRequestId(request.requestId))
        return ValidationIssue { "request", "invalid_request_id", "Request ID must contain 1-128 ASCII ID characters" };
    if (request.generation != generation)
        return ValidationIssue { "request", "wrong_generation", "Request belongs to a different project activation" };
    if (request.commandVersion != 1)
        return ValidationIssue { "request", "unsupported_command_version", "Only command version 1 is supported" };
    if (request.undoGroup && (!validRequestId(*request.undoGroup) || !std::holds_alternative<Apply>(request.action)))
        return ValidationIssue { "request", "invalid_undo_group", "Undo groups require a valid ID and an Apply action" };
    if (const auto* apply = std::get_if<Apply>(&request.action)) {
        if (apply->commands.size() > 4096)
            return ValidationIssue { "request", "too_many_commands", "A transaction may contain at most 4096 commands" };
        if (apply->pluginUndoStates.size() > apply->commands.size())
            return ValidationIssue { "request", "invalid_undo_state", "Each captured plugin state must correspond to a command" };
        if (!apply->pluginUndoStates.empty() && request.undoGroup)
            return ValidationIssue { "request", "invalid_undo_group", "Captured plugin state cannot be joined to other edits" };
    }

    return std::nullopt;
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
            if (c.barOne) j["value"]["barOneTick"] = c.barOne->value;
        } else if constexpr (std::is_same_v<T, SetMusicalKey>) {
            j["value"] = c.value ? Json { { "root", c.value->root }, { "scale", static_cast<int>(c.value->scale) } } : Json(nullptr);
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
        if (!apply->pluginUndoStates.empty()) {
            j["pluginUndoStates"] = Json::array();
            for (const auto& undo : apply->pluginUndoStates) j["pluginUndoStates"].push_back(commandJson(Command { undo }));
        }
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
    else if constexpr (std::is_same_v<T, TimelineMarker>) return p.markers;
    else if constexpr (std::is_same_v<T, TakeGroup>) return p.takeGroups;
    else if constexpr (std::is_same_v<T, TrackFolder>) return p.trackFolders;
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
    if (c.barOne) {
        p.barOne = *c.barOne;
        if (p.barOne.value != 0) p.schemaVersion = std::max(p.schemaVersion, barOriginProjectSchema);
    }
    return std::nullopt;
}

std::optional<ValidationIssue> applyCommand(Project& p, const SetMusicalKey& command)
{
    p.musicalKey = command.value;
    if (p.musicalKey) p.schemaVersion = std::max(p.schemaVersion, musicalKeyProjectSchema);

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
    if constexpr (std::is_same_v<T, Track>) {
        if (c.value.frozen) p.schemaVersion = std::max(p.schemaVersion, frozenTrackProjectSchema);
        if (!c.value.drumPads.empty()) p.schemaVersion = std::max(p.schemaVersion, drumPadProjectSchema);
    }
    if constexpr (std::is_same_v<T, Plugin>)
        if (c.value.sidechainSource) p.schemaVersion = std::max(p.schemaVersion, sidechainProjectSchema);
    if constexpr (std::is_same_v<T, Route>)
        if (c.value.instrumentOutput) p.schemaVersion = std::max(p.schemaVersion, instrumentOutputProjectSchema);
    if constexpr (std::is_same_v<T, Pattern>)
        if (!c.value.controls.empty()) p.schemaVersion = std::max(p.schemaVersion, 2);
    if constexpr (std::is_same_v<T, TrackFolder>)
        p.schemaVersion = std::max(p.schemaVersion, trackFolderProjectSchema);
    if constexpr (std::is_same_v<T, TimelineMarker>)
        p.schemaVersion = std::max(p.schemaVersion, 3);
    if constexpr (std::is_same_v<T, AudioClip>) {
        if (c.value.hasSampleAdjustment()) p.schemaVersion = std::max(p.schemaVersion, audioSampleProjectSchema);
        if (!c.value.warp.empty()) p.schemaVersion = std::max(p.schemaVersion, manualWarpProjectSchema);
    }
    if constexpr (std::is_same_v<T, AudioClip> || std::is_same_v<T, MidiClip>)
        if (c.value.loop) p.schemaVersion = std::max(p.schemaVersion, clipLoopProjectSchema);
    if constexpr (std::is_same_v<T, TakeGroup>) {
        p.schemaVersion = std::max(p.schemaVersion, c.value.captureGroup || !c.value.takeOrder.empty() ? cycleTakeProjectSchema : 4);
        if (std::ranges::any_of(c.value.audioTakes, [](const auto& source) { return source.second.hasSampleAdjustment(); }))
            p.schemaVersion = std::max(p.schemaVersion, audioSampleProjectSchema);
        if (std::ranges::any_of(c.value.audioTakes, [](const auto& source) { return !source.second.warp.empty(); }))
            p.schemaVersion = std::max(p.schemaVersion, manualWarpProjectSchema);
        const auto hasLoop = [](const auto& source) { return source.second.loop.has_value(); };
        if (std::ranges::any_of(c.value.audioTakes, hasLoop) || std::ranges::any_of(c.value.midiTakes, hasLoop))
            p.schemaVersion = std::max(p.schemaVersion, clipLoopProjectSchema);
    }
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
    if (before.schemaVersion != after.schemaVersion) changes.push_back("schemaVersion");
    if (before.name != after.name) changes.push_back("name");
    if (before.ticksPerQuarter != after.ticksPerQuarter) changes.push_back("ticksPerQuarter");
    if (before.sampleRateHz != after.sampleRateHz) changes.push_back("sampleRateHz");
    if (before.masterGainDb != after.masterGainDb) changes.push_back("masterGainDb");
    if (before.trackOrder != after.trackOrder) changes.push_back("trackOrder");
    if (before.tempoMap != after.tempoMap) changes.push_back("tempoMap");
    if (before.timeSignatures != after.timeSignatures) changes.push_back("timeSignatures");
    if (before.barOne != after.barOne) changes.push_back("barOneTick");
    if (before.musicalKey != after.musicalKey) changes.push_back("musicalKey");
    changedObjects(changes, "tracks", before.tracks, after.tracks);
    changedObjects(changes, "assets", before.assets, after.assets);
    changedObjects(changes, "audioClips", before.audioClips, after.audioClips);
    changedObjects(changes, "patterns", before.patterns, after.patterns);
    changedObjects(changes, "midiClips", before.midiClips, after.midiClips);
    changedObjects(changes, "plugins", before.plugins, after.plugins);
    changedObjects(changes, "routes", before.routes, after.routes);
    changedObjects(changes, "automation", before.automation, after.automation);
    changedObjects(changes, "markers", before.markers, after.markers);
    changedObjects(changes, "takeGroups", before.takeGroups, after.takeGroups);
    changedObjects(changes, "trackFolders", before.trackFolders, after.trackFolders);
    std::sort(changes.begin(), changes.end());
    return changes;
}

template <typename Item, typename Predicate>
bool frozenItemsUnchanged(const std::map<Id, Item>& original, const std::map<Id, Item>& candidate, Predicate belongsToTrack)
{
    const auto containsSame = [&](const auto& input, const auto& output) {
        return std::ranges::all_of(input, [&](const auto& entry) {
            if (!belongsToTrack(entry.second)) return true;

            const auto found = output.find(entry.first);
            return found != output.end() && found->second == entry.second;
        });
    };
    return containsSame(original, candidate) && containsSame(candidate, original);
}

std::optional<Id> changedFrozenTrack(const Project& before, const Project& after)
{
    for (const auto& [id, track] : before.tracks) {
        if (!track.frozen) continue;
        const auto next = after.tracks.find(id);
        if (next == after.tracks.end() || !next->second.frozen) continue;

        const auto ownsClip = [&trackId = id](const auto& clip) { return clip.trackId == trackId; };
        const auto ownsPluginLane = [&track](const AutomationLane& lane) {
            return lane.target == AutomationTarget::pluginParameter
                && std::ranges::find(track.pluginChain, lane.targetId) != track.pluginChain.end();
        };
        if (next->second.frozen != track.frozen || next->second.kind != track.kind || next->second.pluginChain != track.pluginChain
            || next->second.drumPads != track.drumPads
            || !frozenItemsUnchanged(before.audioClips, after.audioClips, ownsClip)
            || !frozenItemsUnchanged(before.midiClips, after.midiClips, ownsClip)
            || !frozenItemsUnchanged(before.takeGroups, after.takeGroups, ownsClip)
            || !frozenItemsUnchanged(before.automation, after.automation, ownsPluginLane))
            return id;

        for (const auto& plugin : track.pluginChain) {
            const auto current = after.plugins.find(plugin);
            if (current == after.plugins.end() || current->second != before.plugins.at(plugin)) return id;
        }
        const auto patternUnchanged = [&](const Id& pattern) {
            const auto current = after.patterns.find(pattern);
            return current != after.patterns.end() && current->second == before.patterns.at(pattern);
        };
        for (const auto& [clipId, clip] : before.midiClips) {
            (void)clipId;
            if (clip.trackId == id && !patternUnchanged(clip.patternId)) return id;
        }
        for (const auto& [groupId, group] : before.takeGroups) {
            (void)groupId;
            if (group.trackId != id) continue;

            for (const auto& [take, clip] : group.midiTakes) {
                (void)take;
                if (!patternUnchanged(clip.patternId)) return id;
            }
        }

    }
    return {};
}

bool equivalentPluginAddress(const Plugin& a, const Plugin& b)
{
    return a.format == b.format && a.identifier == b.identifier && a.bypassed == b.bypassed && a.sidechainSource == b.sidechainSource;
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

std::optional<EditResult> Editor::resultFor(const Id& requestId) const
{
    const auto found = requests_.find(requestId);
    if (found == requests_.end()) return std::nullopt;
    return found->second.result;
}

bool Editor::canUndo() const { return cursor_ != 0; }
bool Editor::canRedo() const { return cursor_ + 1 < history_.size(); }

Editor Editor::checkpointed(Id newGeneration) const
{
    if (newGeneration == generation_) throw std::invalid_argument("Checkpoint requires a fresh generation");
    Editor result(*history_[cursor_], std::move(newGeneration), undoLimit_, requestLimit_);
    result.history_ = history_; result.cursor_ = cursor_; result.undoGroup_ = undoGroup_;
    return result;
}

Editor Editor::copiedForSaveAs(Project persisted, Id newGeneration) const
{
    if (newGeneration == generation_) throw std::invalid_argument("Save As requires a fresh generation");

    Editor result(std::move(persisted), std::move(newGeneration), undoLimit_, requestLimit_);
    const auto saved = result.history_.front();
    result.history_ = history_;
    result.cursor_ = cursor_;
    for (auto& state : result.history_) {
        auto renamed = *state;
        renamed.id = saved->id;
        renamed.name = saved->name;
        state = std::make_shared<const Project>(std::move(renamed));
    }
    result.history_[cursor_] = saved;
    return result;
}

EditPreviewResult Editor::evaluate(const EditRequest& request) const
{
    if (request.baseRevision != revision_)
        return ValidationIssues { { "request", "stale_revision", "Request base revision differs from the active revision" } };

    auto source = snapshot();
    auto target = source.project;
    std::shared_ptr<const Project> undoProject;
    if (const auto* apply = std::get_if<Apply>(&request.action)) {
        if (!apply->pluginUndoStates.empty()) {
            std::set<Id> erased, restoredIds;
            std::map<Id, const Plugin*> replacements;
            for (const auto& command : apply->commands) {
                if (const auto* remove = std::get_if<Erase<Plugin>>(&command)) erased.insert(remove->id);
                if (const auto* replace = std::get_if<Put<Plugin>>(&command); replace && replace->mode == PutMode::replace)
                    replacements.emplace(replace->id, &replace->value);
            }

            auto restored = *target;
            for (const auto& undo : apply->pluginUndoStates) {
                const auto current = target->plugins.find(undo.id);
                if (current == target->plugins.end() || undo.mode != PutMode::replace || !undo.value.stateHash
                    || !restoredIds.insert(undo.id).second || !equivalentPluginAddress(undo.value, current->second))
                    return ValidationIssues { { "plugins/" + undo.id, "invalid_undo_state", "Captured state must match an existing plugin" } };

                const auto replacement = replacements.find(undo.id);
                const bool replacesState = replacement != replacements.end() && replacement->second->stateHash
                    && equivalentPluginAddress(*replacement->second, current->second);
                if (!replacesState && !erased.contains(undo.id))
                    return ValidationIssues { { "plugins/" + undo.id, "invalid_undo_state", "Captured state requires preset replacement or plugin removal" } };

                restored.plugins.at(undo.id) = undo.value;
            }

            auto validation = validateProject(restored);
            if (!validation.empty()) return validation;

            undoProject = std::make_shared<const Project>(std::move(restored));
        }
        Project candidate = *target;
        for (std::size_t i = 0; i < apply->commands.size(); ++i) {
            auto issue = std::visit([&](const auto& command) { return applyCommand(candidate, command); }, apply->commands[i]);
            if (issue) {
                issue->path = "commands/" + std::to_string(i) + "/" + issue->path;
                return ValidationIssues { std::move(*issue) };
            }
        }

        if (const auto frozen = changedFrozenTrack(*target, candidate))
            return ValidationIssues { { "tracks/" + *frozen, "frozen_track", "트랙 고정을 해제한 뒤 원본 클립과 장치를 편집해주세요." } };

        auto serialised = writeProjectJson(candidate);
        if (auto* errors = std::get_if<ValidationIssues>(&serialised)) return std::move(*errors);
        if (candidate != *target) target = std::make_shared<const Project>(std::move(candidate));
    } else if (std::holds_alternative<Undo>(request.action)) {
        if (!canUndo())
            return ValidationIssues { { "request", "nothing_to_undo", "Undo history is empty" } };
        target = history_[cursor_ - 1];
    } else {
        if (!canRedo())
            return ValidationIssues { { "request", "nothing_to_redo", "Redo history is empty" } };
        target = history_[cursor_ + 1];
    }

    auto changes = changedPaths(undoProject ? *undoProject : *source.project, *target);
    if (!changes.empty() && revision_ == std::numeric_limits<Revision>::max())
        return ValidationIssues { { "request", "revision_exhausted", "Activate a new generation before continuing" } };
    return EditPreview { std::move(source), std::move(target), std::move(changes), std::move(undoProject) };
}

EditPreviewResult Editor::preview(const EditRequest& request) const
{
    if (auto issue = validateRequest(request, generation_)) return ValidationIssues { std::move(*issue) };

    try {
        const auto identity = fingerprint(request);
        if (const auto cached = requests_.find(request.requestId); cached != requests_.end() && cached->second.fingerprint != identity)
            return ValidationIssues { { "request", "request_id_conflict", "Request ID was used for different content" } };
    } catch (const Json::exception&) {
        return ValidationIssues { { "request", "invalid_payload", "Request contains invalid UTF-8 or JSON values" } };
    }

    return evaluate(request);
}

EditResult Editor::execute(const EditRequest& request, const SnapshotValidator& prepare)
{
    const auto reject = [&](std::string code, std::string message) {
        return EditResult { false, revision_, {}, { { "request", std::move(code), std::move(message) } } };
    };
    if (auto issue = validateRequest(request, generation_)) return { false, revision_, {}, { std::move(*issue) } };

    std::string identity;
    try { identity = fingerprint(request); }
    catch (const Json::exception&) { return reject("invalid_payload", "Request contains invalid UTF-8 or JSON values"); }
    if (const auto cached = requests_.find(request.requestId); cached != requests_.end()) {
        if (cached->second.fingerprint != identity) return reject("request_id_conflict", "Request ID was used for different content");
        return cached->second.result;
    }
    if (requests_.size() >= requestLimit_)
        return reject("request_capacity", "Request ledger is full; persist and activate a new generation before continuing");

    auto evaluated = evaluate(request);
    if (auto* errors = std::get_if<ValidationIssues>(&evaluated)) {
        EditResult result { false, revision_, {}, std::move(*errors) };
        requests_.emplace(request.requestId, CachedRequest { std::move(identity), result });
        return result;
    }

    auto preview = std::get<EditPreview>(std::move(evaluated));
    if (preview.changedPaths.empty()) {
        EditResult result { true, revision_, {}, {} };
        requests_.emplace(request.requestId, CachedRequest { std::move(identity), result });
        return result;
    }

    auto nextHistory = history_;
    auto nextCursor = cursor_;
    std::optional<Id> nextUndoGroup;
    if (std::holds_alternative<Apply>(request.action)) {
        const bool join = request.undoGroup && request.undoGroup == undoGroup_ && cursor_ > 0 && cursor_ + 1 == history_.size();
        nextHistory.erase(nextHistory.begin() + static_cast<std::ptrdiff_t>(cursor_ + 1), nextHistory.end());
        if (preview.undoProject) nextHistory[cursor_] = std::move(preview.undoProject);
        if (join) nextHistory.back() = std::move(preview.candidate);
        else nextHistory.push_back(std::move(preview.candidate));
        if (nextHistory.size() > undoLimit_ + 1) nextHistory.erase(nextHistory.begin());
        nextCursor = nextHistory.size() - 1;
        nextUndoGroup = request.undoGroup;
    } else if (std::holds_alternative<Undo>(request.action)) {
        --nextCursor;
    } else {
        ++nextCursor;
    }

    EditResult result { true, revision_ + 1, std::move(preview.changedPaths), {} };
    if (prepare) {
        auto issues = prepare({ nextHistory[nextCursor], generation_, result.revision });
        if (!issues.empty()) result = { false, revision_, {}, std::move(issues) };
    }

    // Allocate the result ledger before committing state. No throwing work follows.
    requests_.emplace(request.requestId, CachedRequest { std::move(identity), result });
    if (result.accepted) {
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
