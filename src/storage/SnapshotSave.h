#pragma once

#include "ProjectStore.h"

namespace ayotbi::storage {

struct SnapshotIdentity {
    project::Id projectId;
    project::Id generation;
    project::Revision revision = 0;
    bool operator==(const SnapshotIdentity&) const = default;
};

enum class PluginSavePolicy { stoppedOnly, whileRunning, preserveModelState };
struct SnapshotRuntime {
    SnapshotIdentity identity;
    bool transportStopped = false;
};
struct CapturedPluginState {
    project::PluginFormat format = project::PluginFormat::vst3;
    std::string identifier;
    std::vector<char> bytes;
    std::map<std::string, double> parameters;
};

// The host must observe plugin edits through the project editor before capture.
// Methods run on the plugin API's control/message thread, never an audio callback.
class PluginSnapshotSource {
public:
    virtual ~PluginSnapshotSource() = default;
    [[nodiscard]] virtual SnapshotRuntime runtime() const = 0;
    [[nodiscard]] virtual PluginSavePolicy savePolicy(const project::Id&) const = 0;
    [[nodiscard]] virtual StoreResult<CapturedPluginState> capture(const project::Id&) = 0;
};

struct CapturedProjectSnapshot {
    project::ProjectSnapshot source;
    std::map<project::Id, CapturedPluginState> plugins;
    std::set<project::Id> preservedPlugins {};
};
struct SavedProjectSnapshot {
    std::string documentHash;
    project::ProjectSnapshot source;
    // A completed save must not mark a newer edit or another activation clean.
    [[nodiscard]] bool matches(const project::ProjectSnapshot&) const;
};

[[nodiscard]] StoreResult<CapturedProjectSnapshot> captureProjectSnapshot(
    const project::Editor&, PluginSnapshotSource&);
[[nodiscard]] StoreResult<project::ProjectSnapshot> materialiseProjectSnapshot(
    const CapturedProjectSnapshot&, const project::ProjectSnapshot& activeAtDispatch, ProjectStore&);

// Pass a fresh control-thread snapshot when dispatching the save. Immutable input
// allows blocking file I/O on a worker without accessing the live editor.
// Check SavedProjectSnapshot::matches on the control thread before marking clean.
[[nodiscard]] StoreResult<SavedProjectSnapshot> saveProjectSnapshot(
    const CapturedProjectSnapshot&, const project::ProjectSnapshot& activeAtDispatch, ProjectStore&,
    std::optional<std::string> expectedDocumentHash);

struct ProjectCopyDestination {
    std::filesystem::path folder;
    ProjectIdentity identity;
    std::vector<std::shared_ptr<const project::Project>> retainedProjects;
    std::function<bool()> cancelled;
};

[[nodiscard]] StoreResult<StoredProject> saveProjectCopy(const CapturedProjectSnapshot&,
    const project::ProjectSnapshot& activeAtDispatch, const ProjectStore& source, const ProjectCopyDestination&);

}
