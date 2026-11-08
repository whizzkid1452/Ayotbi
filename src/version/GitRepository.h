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
};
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

private:
    [[nodiscard]] process::CommandResult command(const std::vector<std::string>&, const std::filesystem::path& worktree,
        const std::filesystem::path& repository, const std::optional<std::filesystem::path>& index = {},
        const std::function<bool()>& cancelled = {}, bool installLfsHooks = false) const;
    [[nodiscard]] RepositoryStatus inspect() const;
    [[nodiscard]] project::Id requireManaged() const;
    std::filesystem::path root_;
    GitTools tools_;
};

}
