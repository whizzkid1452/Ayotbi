#pragma once

#include "storage/SnapshotSave.h"

namespace ayotbi::session {

class PreparedRuntimeUpdate {
public:
    virtual ~PreparedRuntimeUpdate() = default;
    [[nodiscard]] virtual const project::ProjectSnapshot& target() const = 0;
    // Validation and resource preparation finish before acceptance. Commit runs
    // on the control thread and cannot report a recoverable failure.
    virtual void commit() noexcept = 0;
};

class ProjectRuntime {
public:
    virtual ~ProjectRuntime() = default;
    [[nodiscard]] virtual storage::PluginSnapshotSource& pluginSnapshots() = 0;
    virtual void stop() = 0;
    // An empty update requests the existing full-runtime preparation path.
    [[nodiscard]] virtual storage::StoreResult<std::unique_ptr<PreparedRuntimeUpdate>> prepareUpdate(const project::ProjectSnapshot&)
    { return std::unique_ptr<PreparedRuntimeUpdate> {}; }
};

using RuntimeFactory = std::function<storage::StoreResult<std::unique_ptr<ProjectRuntime>>(const project::ProjectSnapshot&)>;

// One control-thread owner. UI and adapters submit commands through this session.
class ProjectSession {
public:
    ProjectSession(project::Project, project::Id generation, RuntimeFactory);
    ProjectSession(project::Editor, RuntimeFactory);
    [[nodiscard]] project::EditPreviewResult preview(const project::EditRequest&) const;
    [[nodiscard]] project::EditResult execute(const project::EditRequest&);
    [[nodiscard]] storage::StoreResult<std::monostate> open(project::Project, project::Id generation);
    [[nodiscard]] storage::StoreResult<std::monostate> checkpoint(const project::ProjectSnapshot& persisted, project::Id newGeneration);
    [[nodiscard]] const project::Editor& editor() const;
    [[nodiscard]] ProjectRuntime& runtime();

private:
    RuntimeFactory prepare_;
    std::unique_ptr<project::Editor> editor_;
    std::unique_ptr<ProjectRuntime> runtime_;
    // Plugin creation may pump native messages. Reentrant mutations are rejected.
    bool preparing_ = false;
};

}
