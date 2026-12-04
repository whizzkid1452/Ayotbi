#include "SnapshotSave.h"
#include "FileIO.h"

#include <cmath>
#include <exception>

namespace ayotbi::storage {
namespace {
constexpr std::size_t maxPluginStateBytes = 64 * 1024 * 1024;
constexpr std::size_t maxSnapshotStateBytes = 256 * 1024 * 1024;

SnapshotIdentity identity(const project::ProjectSnapshot& snapshot)
{
    return { snapshot.project ? snapshot.project->id : "", snapshot.generation, snapshot.revision };
}
bool sameSnapshot(const project::ProjectSnapshot& before, const project::ProjectSnapshot& after)
{
    return before.project && before.project == after.project && identity(before) == identity(after);
}
StoreError stale() { return { "stale_snapshot", "Project changed while collecting plugin state", {} }; }
std::optional<StoreError> validateCapture(const CapturedProjectSnapshot& captured)
{
    if (!captured.source.project || captured.source.generation.empty())
        return StoreError { "invalid_snapshot", "Snapshot requires a project and generation", {} };
    const auto& project = *captured.source.project;
    if (auto issues = project::validateProject(project); !issues.empty())
        return StoreError { "invalid_project", "Source project failed validation", std::move(issues) };
    if (captured.plugins.size() + captured.preservedPlugins.size() != project.plugins.size())
        return StoreError { "incomplete_plugin_snapshot", "Every model plugin requires a captured or preserved state", {} };
    std::size_t total = 0;
    for (const auto& [id, plugin] : project.plugins) {
        const auto found = captured.plugins.find(id);
        if (captured.preservedPlugins.contains(id) && found == captured.plugins.end()) continue;
        if (found == captured.plugins.end() || captured.preservedPlugins.contains(id))
            return StoreError { "incomplete_plugin_snapshot", "Missing captured plugin: " + id, {} };
        const auto& state = found->second;
        if (state.format != plugin.format || state.identifier != plugin.identifier)
            return StoreError { "plugin_identity_mismatch", "Runtime plugin differs from the model: " + id, {} };
        if (state.bytes.size() > maxPluginStateBytes || state.bytes.size() > maxSnapshotStateBytes - total)
            return StoreError { "plugin_state_too_large", "Plugin states exceed the snapshot size limit", {} };
        total += state.bytes.size();
        for (const auto& [parameter, value] : state.parameters)
            if (parameter.empty() || !std::isfinite(value) || value < 0 || value > 1)
                return StoreError { "invalid_plugin_parameter", "Invalid captured parameter: " + id, {} };
    }
    return std::nullopt;
}
}

bool SavedProjectSnapshot::matches(const project::ProjectSnapshot& current) const
{
    return sameSnapshot(source, current);
}

StoreResult<CapturedProjectSnapshot> captureProjectSnapshot(const project::Editor& editor, PluginSnapshotSource& source)
{
    CapturedProjectSnapshot captured { editor.snapshot(), {} };
    const auto expected = identity(captured.source);
    try {
        if (source.runtime().identity != expected)
            return StoreError { "runtime_snapshot_mismatch", "Engine and project revisions differ", {} };
        std::size_t total = 0;
        for (const auto& [id, plugin] : captured.source.project->plugins) {
            (void)plugin;
            const auto policy = source.savePolicy(id);
            if (policy == PluginSavePolicy::preserveModelState) {
                captured.preservedPlugins.insert(id);
                continue;
            }
            if (policy != PluginSavePolicy::stoppedOnly && policy != PluginSavePolicy::whileRunning)
                return StoreError { "invalid_capture_policy", "Unknown plugin capture policy", {} };
            const auto check = [&]() -> std::optional<StoreError> {
                if (!sameSnapshot(captured.source, editor.snapshot())) return stale();
                const auto runtime = source.runtime();
                if (runtime.identity != expected)
                    return StoreError { "runtime_snapshot_mismatch", "Engine changed during state capture", {} };
                if (policy == PluginSavePolicy::stoppedOnly && !runtime.transportStopped)
                    return StoreError { "transport_not_stopped", "Stop transport before capturing plugin: " + id, {} };
                return std::nullopt;
            };
            if (const auto error = check()) return *error;
            auto state = source.capture(id);
            if (const auto* error = std::get_if<StoreError>(&state)) return *error;
            if (const auto error = check()) return *error;
            auto pluginState = std::get<CapturedPluginState>(std::move(state));
            if (pluginState.bytes.size() > maxPluginStateBytes || pluginState.bytes.size() > maxSnapshotStateBytes - total)
                return StoreError { "plugin_state_too_large", "Plugin states exceed the snapshot size limit", {} };
            total += pluginState.bytes.size();
            captured.plugins.emplace(id, std::move(pluginState));
        }
        if (!sameSnapshot(captured.source, editor.snapshot())) return stale();
        if (source.runtime().identity != expected)
            return StoreError { "runtime_snapshot_mismatch", "Engine changed during state capture", {} };
        if (const auto error = validateCapture(captured)) return *error;
        return captured;
    } catch (const std::exception& error) {
        return StoreError { "plugin_capture_failed", error.what(), {} };
    }
}

StoreResult<project::ProjectSnapshot> materialiseProjectSnapshot(const CapturedProjectSnapshot& captured,
    const project::ProjectSnapshot& activeAtDispatch, ProjectStore& store)
{
    if (!sameSnapshot(captured.source, activeAtDispatch)) return stale();
    if (const auto error = validateCapture(captured)) return *error;
    auto document = *captured.source.project;
    for (const auto& [id, state] : captured.plugins) {
        auto imported = store.importPluginState(state.bytes);
        if (const auto* error = std::get_if<StoreError>(&imported)) return *error;
        auto& plugin = document.plugins.at(id);
        plugin.stateHash = std::get<std::string>(std::move(imported));
        plugin.parameters = state.parameters;
        plugin.parameterOverrides.clear();
    }
    // The persisted representation gains content references without creating an edit.
    return project::ProjectSnapshot { std::make_shared<const project::Project>(std::move(document)),
        captured.source.generation, captured.source.revision };
}
StoreResult<SavedProjectSnapshot> saveProjectSnapshot(const CapturedProjectSnapshot& captured,
    const project::ProjectSnapshot& activeAtDispatch, ProjectStore& store, std::optional<std::string> expectedDocumentHash)
{
    auto prepared = materialiseProjectSnapshot(captured, activeAtDispatch, store);
    if (const auto* error = std::get_if<StoreError>(&prepared)) return *error;
    auto saved = store.save(std::get<project::ProjectSnapshot>(prepared), std::move(expectedDocumentHash));
    if (const auto* error = std::get_if<StoreError>(&saved)) return *error;
    return SavedProjectSnapshot { std::get<SaveResult>(std::move(saved)).documentHash, captured.source };
}

StoreResult<StoredProject> saveProjectCopy(const CapturedProjectSnapshot& captured,
    const project::ProjectSnapshot& activeAtDispatch, const ProjectStore& source, const ProjectCopyDestination& destination)
{
    if (!sameSnapshot(captured.source, activeAtDispatch)) return stale();

    namespace fs = std::filesystem;
    try {
        const auto folder = fs::absolute(destination.folder).lexically_normal();
        const auto parent = folder.parent_path();
        detail::rejectSymlink(parent);
        detail::rejectSymlink(folder);
        if (!fs::is_directory(parent) || fs::exists(folder))
            return StoreError { "copy_destination", "Choose a new project name in an existing folder", {} };

        detail::StagedDirectory staged(parent);
        ProjectStore output(staged.path());
        const auto copied = source.copyProjectContentTo(output, destination.retainedProjects, destination.cancelled);
        if (const auto* error = std::get_if<StoreError>(&copied)) return *error;

        auto prepared = materialiseProjectSnapshot(captured, activeAtDispatch, output);
        if (const auto* error = std::get_if<StoreError>(&prepared)) return *error;
        auto snapshot = std::get<project::ProjectSnapshot>(std::move(prepared));
        auto document = *snapshot.project;
        document.id = destination.identity.id;
        document.name = destination.identity.name;
        snapshot.project = std::make_shared<const project::Project>(document);

        auto saved = output.save(snapshot, {});
        if (const auto* error = std::get_if<StoreError>(&saved)) return *error;
        if (destination.cancelled && destination.cancelled())
            return StoreError { "cancelled", "Project copy cancelled", {} };

        staged.publish(folder);
        return StoredProject { std::move(document), std::get<SaveResult>(std::move(saved)).documentHash };
    } catch (const std::exception& error) {
        return StoreError { "storage_io", error.what(), {} };
    }
}
}
