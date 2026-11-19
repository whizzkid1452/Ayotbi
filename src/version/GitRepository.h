#pragma once

#include "storage/ProjectStore.h"
#include "process/Command.h"
#include "project/ProjectDiff.h"
#include "project/MusicDiff.h"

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
struct BranchCreateRequest {
    std::string name, sourceBranch, expectedHead;
    std::optional<std::string> startCommit = {};
};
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
struct GraphEntry {
    std::string commit, subject, author, references;
    std::vector<std::string> parents;
    std::string email, timestamp, body;
    bool operator==(const GraphEntry&) const = default;
};
struct GraphReference {
    std::string name, commit;
    bool operator==(const GraphReference&) const = default;
};
struct GraphPage {
    std::vector<GraphEntry> entries;
    std::vector<GraphReference> references;
    bool hasMore = false;
};
enum class CommitStage { prepared, objectWritten, refUpdated, indexPublished };

struct BranchRef { std::string name, commit; };
struct MergeRequest {
    BranchRef left, right;
    std::vector<project::MergeResolution> resolutions;
};
struct MergePreview {
    MergeRequest request;
    std::string baseCommit;
    project::ProjectMergeResult result;
    std::vector<project::MusicChange> changes;
};
// The state a pull expects of the workspace it updates. The saved document must be the version recorded at
// expectedHead: a pull never mixes the remote version with changes that were not committed.
struct BranchAdvance {
    std::string branch, expectedHead, expectedDocumentHash;
};
struct VersionComparison {
    std::string beforeCommit, afterCommit;
    std::vector<project::MusicChange> changes;
};

class MergeCandidate {
public:
    ~MergeCandidate();
    MergeCandidate(const MergeCandidate&) = delete;
    MergeCandidate& operator=(const MergeCandidate&) = delete;
    [[nodiscard]] const std::filesystem::path& folder() const { return folder_; }
    [[nodiscard]] const storage::StoredProject& stored() const { return stored_; }

private:
    friend class GitRepository;
    MergeCandidate(std::filesystem::path owner, std::filesystem::path folder, MergeRequest, storage::StoredProject);
    std::filesystem::path owner_, folder_;
    MergeRequest request_;
    storage::StoredProject stored_;
};

[[nodiscard]] GitTools discoverTools();

// Project history is independent from the editor's Undo and recovery journal.
// Every Git invocation addresses this root's .git explicitly, never a parent repo.
class GitRepository {
public:
    GitRepository(std::filesystem::path root, GitTools tools = discoverTools());
    [[nodiscard]] storage::StoreResult<RepositoryStatus> status() const;
    [[nodiscard]] storage::StoreResult<RepositoryStatus> initialise();
    [[nodiscard]] storage::StoreResult<std::set<std::string>> trackedAudio() const;
    [[nodiscard]] storage::StoreResult<CommitResult> commitSaved(const CommitRequest&, const std::function<bool()>& cancelled = {},
        const std::function<void(CommitStage)>& observer = {});
    [[nodiscard]] storage::StoreResult<std::vector<HistoryEntry>> history(int limit = 25) const;
    [[nodiscard]] storage::StoreResult<GraphPage> graphHistory(int limit = 80, std::size_t offset = 0,
        const std::string& reference = {}, const std::vector<GraphReference>& expected = {}) const;
    [[nodiscard]] storage::StoreResult<RepositoryLayout> layout() const;
    [[nodiscard]] storage::StoreResult<std::vector<BranchInfo>> branches(int limit = 100) const;
    [[nodiscard]] storage::StoreResult<std::string> branchHead(const std::string&) const;
    [[nodiscard]] storage::StoreResult<BranchInfo> createBranch(const BranchCreateRequest&);
    [[nodiscard]] storage::StoreResult<WorkspaceCandidate> prepareWorkspace(const std::string& branch, const std::string& expectedHead,
        const std::function<bool()>& cancelled = {}, const std::function<void(WorkspaceStage)>& observer = {}) const;
    [[nodiscard]] storage::StoreResult<std::monostate> activateWorkspace(const WorkspaceCandidate&, const std::function<bool()>& cancelled = {}) const;
    [[nodiscard]] storage::StoreResult<std::filesystem::path> activeWorkspace() const;
    [[nodiscard]] storage::StoreResult<VersionComparison> compareWorkingVersion(const std::string& base,
        const project::Project&, const std::function<bool()>& cancelled = {}) const;
    [[nodiscard]] storage::StoreResult<VersionComparison> compareVersions(const std::string& before, const std::string& after,
        const std::function<bool()>& cancelled = {}) const;
    [[nodiscard]] storage::StoreResult<MergePreview> previewMerge(const MergeRequest&, const std::function<bool()>& cancelled = {}) const;
    // The project document recorded in a commit.
    [[nodiscard]] storage::StoreResult<project::Project> committedModel(const std::string& commit) const;
    // The commit author Git would use: repository settings first, then the user's own global Git settings.
    [[nodiscard]] storage::StoreResult<std::optional<Author>> configuredAuthor() const;
    // Stores the author in this repository's settings so later commits do not ask again.
    [[nodiscard]] storage::StoreResult<std::monostate> setAuthor(const Author&) const;
    [[nodiscard]] storage::StoreResult<std::shared_ptr<const MergeCandidate>> prepareMerge(const MergeRequest&, const std::function<bool()>& cancelled = {}) const;
    [[nodiscard]] storage::StoreResult<CommitResult> publishMerge(const MergeCandidate&, const std::string& resultBranch,
        const Author&, const std::string& message, const std::function<bool()>& cancelled = {}, const std::function<void(CommitStage)>& observer = {}) const;
    // The commit a merge parent names: a local branch, or a remote-tracking ref written by a fetch (refs/remotes/ayotbi/…).
    [[nodiscard]] storage::StoreResult<std::string> parentHead(const std::string& name) const;
    // Copies the media a project needs into this workspace from Git LFS storage (or a merge candidate), so the project can be
    // opened here before the branch moves. Content already present is kept; nothing else changes.
    [[nodiscard]] storage::StoreResult<std::monostate> importMedia(const project::Project&, const MergeCandidate* = nullptr,
        const std::function<bool()>& cancelled = {}) const;
    // A fast-forward pull: moves this workspace's branch to a commit that contains its head and replaces the saved project
    // with the one recorded there, copying its media from Git LFS storage.
    [[nodiscard]] storage::StoreResult<CommitResult> fastForward(const BranchAdvance&, const std::string& commit,
        const std::function<bool()>& cancelled = {}) const;
    // A merging pull: records the candidate as a merge commit on its left parent, this workspace's branch, and replaces the
    // saved project with the merge result. Unlike publishMerge() the current branch moves; nothing else does.
    [[nodiscard]] storage::StoreResult<CommitResult> mergeIntoBranch(const BranchAdvance&, const MergeCandidate&, const Author&,
        const std::string& message, const std::function<bool()>& cancelled = {}) const;

private:
    [[nodiscard]] process::CommandResult command(const std::vector<std::string>&, const std::filesystem::path& worktree,
        const std::filesystem::path& repository, const std::optional<std::filesystem::path>& index = {},
        const std::function<bool()>& cancelled = {}, bool installLfsHooks = false, std::size_t outputLimitBytes = 4 * 1024 * 1024,
        const std::optional<std::filesystem::path>& inputFile = {}) const;
    struct CommitObject { std::string commit, sourceHash; std::filesystem::path index; };
    [[nodiscard]] CommitObject writeCommitObject(const project::Project&, const storage::ProjectStore&, const std::filesystem::path& stage,
        const std::filesystem::path& repository, const Author&, const std::string& message, const std::vector<std::string>& parents,
        const std::function<bool()>&, const std::function<void(CommitStage)>&, bool* preserve) const;
    void createRef(const std::string& name, const std::string& commit, const std::vector<BranchRef>& expected, const std::function<bool()>& cancelled) const;
    void requireAdvance(const BranchAdvance&) const;
    void requireProjectTree(const std::string& commit, const project::Project&, const std::function<bool()>& cancelled) const;
    [[nodiscard]] CommitResult advanceWorkspace(const BranchAdvance&, const std::string& commit, const project::Project&,
        const std::function<bool()>& cancelled) const;
    [[nodiscard]] RepositoryStatus inspect() const;
    [[nodiscard]] project::Id requireManaged() const;
    [[nodiscard]] RepositoryLayout readLayout() const;
    [[nodiscard]] storage::StoredProject committedProject(const std::string& commit, const std::function<bool()>& cancelled = {}) const;
    std::filesystem::path root_;
    GitTools tools_;
};

}
