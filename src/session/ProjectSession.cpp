#include "ProjectSession.h"

#include <stdexcept>

namespace ayotbi::session {
namespace {
struct PreparingScope {
    bool& preparing;
    explicit PreparingScope(bool& value) : preparing(value) { preparing = true; }
    ~PreparingScope() { preparing = false; }
};

storage::StoreResult<std::unique_ptr<ProjectRuntime>> prepareRuntime(
    const RuntimeFactory& factory, const project::ProjectSnapshot& snapshot)
{
    try {
        auto prepared = factory(snapshot);
        if (auto* error = std::get_if<storage::StoreError>(&prepared)) return *error;
        auto runtime = std::get<std::unique_ptr<ProjectRuntime>>(std::move(prepared));
        if (!runtime) return storage::StoreError { "missing_runtime", "Engine returned no prepared project", {} };
        const auto identity = runtime->pluginSnapshots().runtime().identity;
        if (identity.projectId != snapshot.project->id || identity.generation != snapshot.generation
            || identity.revision != snapshot.revision)
            return storage::StoreError { "runtime_snapshot_mismatch", "Prepared engine does not represent the candidate model", {} };
        return runtime;
    } catch (const std::exception& error) {
        return storage::StoreError { "runtime_prepare_failed", error.what(), {} };
    }
}
}

ProjectSession::ProjectSession(project::Project project, project::Id generation, RuntimeFactory factory)
    : ProjectSession(project::Editor(std::move(project), std::move(generation)), std::move(factory))
{
}

ProjectSession::ProjectSession(project::Editor editor, RuntimeFactory factory)
    : prepare_(std::move(factory)), editor_(std::make_unique<project::Editor>(std::move(editor)))
{
    if (!prepare_) throw std::invalid_argument("Project session requires an engine factory");
    auto prepared = prepareRuntime(prepare_, editor_->snapshot());
    if (const auto* error = std::get_if<storage::StoreError>(&prepared))
        throw std::runtime_error(error->code + ": " + error->message);
    runtime_ = std::get<std::unique_ptr<ProjectRuntime>>(std::move(prepared));
}

const project::Editor& ProjectSession::editor() const { return *editor_; }
ProjectRuntime& ProjectSession::runtime() { return *runtime_; }

project::EditPreviewResult ProjectSession::preview(const project::EditRequest& request) const
{
    return editor_->preview(request);
}

project::EditResult ProjectSession::execute(const project::EditRequest& request)
{
    if (preparing_) return { false, editor_->snapshot().revision, {}, { { "session", "session_busy", "An engine transition is already being prepared" } } };
    PreparingScope scope(preparing_);
    std::unique_ptr<ProjectRuntime> prepared;
    std::unique_ptr<PreparedRuntimeUpdate> update;
    const auto* apply = std::get_if<project::Apply>(&request.action);
    const bool replacePluginState = apply && !apply->pluginUndoStates.empty();
    const auto result = editor_->execute(request, [&](const project::ProjectSnapshot& candidate) {
        try {
            storage::StoreResult<std::unique_ptr<PreparedRuntimeUpdate>> staged;
            if (!replacePluginState) staged = runtime_->prepareUpdate(candidate);
            if (const auto* error = std::get_if<storage::StoreError>(&staged))
                return project::ValidationIssues { { "runtime", error->code, error->message } };
            update = std::get<std::unique_ptr<PreparedRuntimeUpdate>>(std::move(staged));
            if (update) {
                const auto& target = update->target();
                if (target.project != candidate.project || target.generation != candidate.generation || target.revision != candidate.revision)
                    return project::ValidationIssues { { "runtime", "runtime_update_mismatch", "Prepared update does not target the candidate snapshot" } };
                return project::ValidationIssues {};
            }
        } catch (const std::exception& error) {
            return project::ValidationIssues { { "runtime", "runtime_update_failed", error.what() } };
        }
        auto runtime = prepareRuntime(prepare_, candidate);
        if (const auto* error = std::get_if<storage::StoreError>(&runtime))
            return project::ValidationIssues { { "runtime", error->code, error->message } };
        prepared = std::get<std::unique_ptr<ProjectRuntime>>(std::move(runtime));
        try { runtime_->stop(); }
        catch (const std::exception& error) { return project::ValidationIssues { { "runtime", "runtime_stop_failed", error.what() } }; }
        return project::ValidationIssues {};
    });
    if (result.accepted && prepared) runtime_.swap(prepared);
    else if (result.accepted && update) update->commit();
    return result;
}

storage::StoreResult<std::monostate> ProjectSession::open(project::Project project, project::Id generation)
{
    if (preparing_) return storage::StoreError { "session_busy", "An engine transition is already being prepared", {} };
    if (generation == editor_->snapshot().generation)
        return storage::StoreError { "reused_generation", "Opening a project requires a fresh activation generation", {} };
    PreparingScope scope(preparing_);
    try {
        auto candidate = std::make_unique<project::Editor>(std::move(project), std::move(generation));
        auto prepared = prepareRuntime(prepare_, candidate->snapshot());
        if (const auto* error = std::get_if<storage::StoreError>(&prepared)) return *error;
        auto runtime = std::get<std::unique_ptr<ProjectRuntime>>(std::move(prepared));
        runtime_->stop();
        editor_.swap(candidate);
        runtime_.swap(runtime);
        return std::monostate {};
    } catch (const std::exception& error) {
        return storage::StoreError { "project_open_failed", error.what(), {} };
    }
}

storage::StoreResult<std::monostate> ProjectSession::checkpoint(const project::ProjectSnapshot& persisted, project::Id generation)
{
    if (preparing_) return storage::StoreError { "session_busy", "An engine transition is already being prepared", {} };
    const auto current = editor_->snapshot();
    if (persisted.project != current.project || persisted.generation != current.generation || persisted.revision != current.revision)
        return storage::StoreError { "stale_checkpoint", "Project changed before the persisted checkpoint was activated", {} };
    PreparingScope scope(preparing_);
    try {
        auto candidate = std::make_unique<project::Editor>(editor_->checkpointed(std::move(generation)));
        auto prepared = runtime_->prepareUpdate(candidate->snapshot());
        if (const auto* error = std::get_if<storage::StoreError>(&prepared)) return *error;
        auto update = std::get<std::unique_ptr<PreparedRuntimeUpdate>>(std::move(prepared));
        if (!update) return storage::StoreError { "checkpoint_unsupported", "Runtime cannot rebind the same project without rebuilding live plugin state", {} };
        const auto target = update->target(); const auto expected = candidate->snapshot();
        if (target.project != expected.project || target.generation != expected.generation || target.revision != expected.revision)
            return storage::StoreError { "runtime_update_mismatch", "Checkpoint runtime does not target the candidate identity", {} };
        editor_.swap(candidate); update->commit(); return std::monostate {};
    } catch (const std::exception& error) { return storage::StoreError { "checkpoint_failed", error.what(), {} }; }
}
}
