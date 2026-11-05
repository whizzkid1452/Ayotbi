#include "session/ProjectSession.h"

#include <iostream>
#include <stdexcept>

using namespace ayotbi;
namespace {
int checks = 0;
void require(bool value, const char* message)
{
    ++checks;
    if (!value) throw std::runtime_error(message);
}

class Source final : public storage::PluginSnapshotSource {
public:
    explicit Source(const project::ProjectSnapshot& snapshot)
        : state { { snapshot.project->id, snapshot.generation, snapshot.revision }, true } {}
    storage::SnapshotRuntime runtime() const override { return state; }
    storage::PluginSavePolicy savePolicy(const project::Id&) const override { return storage::PluginSavePolicy::stoppedOnly; }
    storage::StoreResult<storage::CapturedPluginState> capture(const project::Id&) override
    {
        return storage::StoreError { "missing_runtime_plugin", "Fixture contains no plugins", {} };
    }
    storage::SnapshotRuntime state;
};

class Runtime final : public session::ProjectRuntime {
public:
    explicit Runtime(const project::ProjectSnapshot& snapshot) : source(snapshot) {}
    storage::PluginSnapshotSource& pluginSnapshots() override { return source; }
    void stop() override { stopped = true; }
    Source source;
    bool stopped = false;
};

project::Project fixture()
{
    project::Project value; value.id = "song"; value.name = "초기 곡"; return value;
}

project::EditRequest edit(std::string id, std::string generation, project::Revision revision, project::EditAction action)
{
    return { std::move(id), std::move(generation), revision, std::move(action), 1 };
}

void testAtomicRuntimeAndHistory()
{
    int preparations = 0;
    bool reject = false;
    bool wrongRevision = false;
    session::ProjectSession song(fixture(), "activation-a", [&](const project::ProjectSnapshot& snapshot)
        -> storage::StoreResult<std::unique_ptr<session::ProjectRuntime>> {
        ++preparations;
        if (reject) return storage::StoreError { "asset_unavailable", "Asset is missing", {} };
        auto result = std::make_unique<Runtime>(snapshot);
        if (wrongRevision) ++result->source.state.identity.revision;
        return std::unique_ptr<session::ProjectRuntime>(std::move(result));
    });
    require(preparations == 1, "Initial model prepares one runtime");
    const auto original = song.editor().snapshot();
    const auto rename = edit("rename", "activation-a", 0, project::Apply { { project::SetSettings { "수정한 곡" } } });
    const auto changed = song.execute(rename);
    require(changed.accepted && changed.revision == 1, "Model edit and engine preparation succeed together");
    require(song.runtime().pluginSnapshots().runtime().identity.revision == 1, "Engine represents the committed model revision");
    require(song.editor().canUndo(), "Successful model edit creates one history step");
    const auto beforeRetry = preparations;
    require(song.execute(rename) == changed && preparations == beforeRetry, "Request retry does not rebuild the runtime");

    reject = true;
    const auto failedRequest = edit("missing-asset", "activation-a", 1, project::Apply { { project::SetSettings { "실패해야 하는 곡" } } });
    const auto failed = song.execute(failedRequest);
    require(!failed.accepted && failed.errors.front().code == "asset_unavailable", "Runtime failure reaches the edit result");
    require(song.editor().snapshot().revision == 1 && song.editor().snapshot().project->name == "수정한 곡", "Failed engine preparation preserves model and revision");
    require(song.editor().canUndo() && !song.editor().canRedo(), "Failed engine preparation preserves history");
    reject = false;
    const auto afterFailure = preparations;
    require(song.execute(failedRequest) == failed && preparations == afterFailure, "Failed retries preserve the original result");
    wrongRevision = true;
    const auto invalid = song.execute(edit("wrong-engine", "activation-a", 1, project::Apply { { project::SetSettings { "不一致" } } }));
    require(!invalid.accepted && invalid.errors.front().code == "runtime_snapshot_mismatch", "Wrong prepared engine revision is rejected");
    wrongRevision = false;

    require(song.execute(edit("undo", "activation-a", 1, project::Undo {})).accepted, "Undo prepares and activates the earlier model");
    require(*song.editor().snapshot().project == *original.project && song.editor().canRedo(), "Undo restores the exact source and exposes redo");
    require(song.runtime().pluginSnapshots().runtime().identity.revision == 2, "Undo engine receives a fresh revision");
    require(song.execute(edit("redo", "activation-a", 2, project::Redo {})).accepted, "Redo reaches the engine");
    require(song.editor().snapshot().project->name == "수정한 곡", "Redo restores the edit");
    const auto beforeNoop = preparations;
    require(song.execute(edit("noop", "activation-a", 3, project::Apply {})).accepted && preparations == beforeNoop,
        "No-op edit does not interrupt the existing runtime");

    reject = true;
    auto other = fixture(); other.id = "other-song";
    require(std::holds_alternative<storage::StoreError>(song.open(other, "activation-b")), "Failed project opening returns an error");
    require(song.editor().snapshot().project->id == "song" && song.editor().snapshot().generation == "activation-a", "Failed open preserves the active project");
    reject = false;
    require(std::holds_alternative<std::monostate>(song.open(other, "activation-b")), "Valid project opens after preparation");
    require(song.editor().snapshot().project->id == "other-song" && !song.editor().canUndo(), "New project has its own history and generation");
    require(song.runtime().pluginSnapshots().runtime().identity.generation == "activation-b", "Engine activation follows the opened project");
    require(!song.execute(edit("stale", "activation-a", 0, project::Apply {})).accepted, "Old project requests cannot edit a newly opened song");
    require(std::holds_alternative<storage::StoreError>(song.open(other, "activation-b")), "Activation IDs are not reused");
}

void testReentrantPreparation()
{
    session::ProjectSession* current = nullptr;
    bool reenter = false;
    bool rejected = false;
    session::ProjectSession song(fixture(), "a", [&](const project::ProjectSnapshot& snapshot)
        -> storage::StoreResult<std::unique_ptr<session::ProjectRuntime>> {
        if (reenter && current) {
            const auto nested = current->execute(edit("nested", "a", 0, project::Apply {}));
            rejected = !nested.accepted && nested.errors.front().code == "session_busy";
        }
        return std::unique_ptr<session::ProjectRuntime>(std::make_unique<Runtime>(snapshot));
    });
    current = &song; reenter = true;
    require(song.execute(edit("outer", "a", 0, project::Apply { { project::SetSettings { "새 곡" } } })).accepted,
        "Outer engine preparation succeeds");
    require(rejected && song.editor().snapshot().revision == 1, "Nested message-loop edits cannot interrupt preparation");
}
}

int main()
{
    try {
        testAtomicRuntimeAndHistory();
        testReentrantPreparation();
        std::cout << checks << " session checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
