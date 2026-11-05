#pragma once

#include "storage/SnapshotSave.h"

namespace ayotbi::session {

class ProjectRuntime {
public:
    virtual ~ProjectRuntime() = default;
    [[nodiscard]] virtual storage::PluginSnapshotSource& pluginSnapshots() = 0;
    virtual void stop() = 0;
};

using RuntimeFactory = std::function<storage::StoreResult<std::unique_ptr<ProjectRuntime>>(const project::ProjectSnapshot&)>;

// One control-thread owner. UI and adapters submit commands through this session.
class ProjectSession {
public:
    ProjectSession(project::Project, project::Id generation, RuntimeFactory);
    [[nodiscard]] project::EditResult execute(const project::EditRequest&);
    [[nodiscard]] storage::StoreResult<std::monostate> open(project::Project, project::Id generation);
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
