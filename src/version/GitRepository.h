#pragma once

#include "storage/ProjectStore.h"
#include "process/Command.h"

namespace ayotbi::version {

struct GitTools { std::filesystem::path git, lfs; };
struct Author { std::string name, email; };
struct RepositoryStatus {
    std::string gitVersion, lfsVersion, branch;
    bool initialised = false;
    std::optional<std::string> head, committedSourceHash;
    std::optional<std::string> savedSourceHash;
};
struct RepositoryLayout {
    std::filesystem::path primaryRoot, commonDirectory, adminDirectory;
    project::Id projectId;
    bool linked = false;
};
struct BranchInfo {
    std::string name, head;
    std::optional<std::filesystem::path> workspace;
    bool managedWorkspace = false;
};
struct BranchCreateRequest { std::string name, sourceBranch, expectedHead; };
struct WorkspaceCandidate {
    std::filesystem::path folder, primaryRoot;
    storage::StoredProject stored;
    std::string branch, expectedHead;
    bool created = false;
};
enum class WorkspaceStage { registered, contentReady, ready };
struct CommitRequest {
    std::string expectedDocumentHash, branch, message;
    std::optional<std::string> expectedHead;
    Author author;
};
struct CommitResult {
    std::string commit, branch, sourceHash;
    bool indexSynchronized = false;
    std::string notice;
};
struct HistoryEntry {
    std::string commit, message, timestamp;
    Author author;
    std::vector<std::string> parents;
};
enum class CommitStage { prepared, objectWritten, refUpdated, indexPublished };

[[nodiscard]] GitTools discoverTools();

// Project history is independent from the editor's Undo and recovery journal.
// Every Git invocation addresses this root's .git explicitly, never a parent repo.
class GitRepository {
public:
    GitRepository(std::filesystem::path root, GitTools tools = discoverTools());
    [[nodiscard]] storage::StoreResult<RepositoryStatus> status() const;
    [[nodiscard]] storage::StoreResult<RepositoryStatus> initialise();
    [[nodiscard]] storage::StoreResult<CommitResult> commitSaved(const CommitRequest&, const std::function<bool()>& cancelled = {},
        const std::function<void(CommitStage)>& observer = {});
    [[nodiscard]] storage::StoreResult<std::vector<HistoryEntry>> history(int limit = 25) const;
    [[nodiscard]] storage::StoreResult<RepositoryLayout> layout() const;
    [[nodiscard]] storage::StoreResult<std::vector<BranchInfo>> branches(int limit = 100) const;
    [[nodiscard]] storage::StoreResult<std::string> branchHead(const std::string&) const;
    [[nodiscard]] storage::StoreResult<BranchInfo> createBranch(const BranchCreateRequest&);
    [[nodiscard]] storage::StoreResult<WorkspaceCandidate> prepareWorkspace(const std::string& branch, const std::string& expectedHead,
        const std::function<bool()>& cancelled = {}, const std::function<void(WorkspaceStage)>& observer = {}) const;
    [[nodiscard]] storage::StoreResult<std::monostate> activateWorkspace(const WorkspaceCandidate&, const std::function<bool()>& cancelled = {}) const;
    [[nodiscard]] storage::StoreResult<std::filesystem::path> activeWorkspace() const;

private:
    [[nodiscard]] process::CommandResult command(const std::vector<std::string>&, const std::filesystem::path& worktree,
        const std::filesystem::path& repository, const std::optional<std::filesystem::path>& index = {},
        const std::function<bool()>& cancelled = {}, bool installLfsHooks = false, std::size_t outputLimitBytes = 4 * 1024 * 1024) const;
    [[nodiscard]] RepositoryStatus inspect() const;
    [[nodiscard]] project::Id requireManaged() const;
    [[nodiscard]] RepositoryLayout readLayout() const;
    [[nodiscard]] storage::StoredProject committedProject(const std::string& commit, const std::function<bool()>& cancelled = {}) const;
    std::filesystem::path root_;
    GitTools tools_;
};

}
