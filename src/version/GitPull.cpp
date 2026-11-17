#include "GitInternal.h"
#include "storage/FileIO.h"

#include <set>

// Bringing a fetched remote branch into the current branch, like `git pull`. The workspace must hold exactly the
// version recorded at HEAD, so a pull replaces the saved project as a whole and never has to combine it with edits.
namespace ayotbi::version {

using namespace detail;

storage::StoreResult<std::string> GitRepository::parentHead(const std::string& name) const
{
    if (!remoteParent(name)) return branchHead(name);
    try {
        const auto info = readLayout();
        checked(command({ "check-ref-format", name }, root_, info.adminDirectory));
        const auto head = trim(checked(command({ "rev-parse", "--verify", name + "^{commit}" }, root_, info.adminDirectory)));
        require(oid(head), "git_oid", "원격 브랜치의 커밋 식별자가 유효하지 않습니다.");
        return head;
    } catch (const std::exception& value) { return detail::error(value); }
}

storage::StoreResult<std::monostate> GitRepository::importMedia(const project::Project& model, const MergeCandidate* candidate,
    const std::function<bool()>& cancelled) const
{
    try {
        const auto info = readLayout();
        require(model.id == info.projectId, "git_project_mismatch", "다른 프로젝트의 미디어는 가져오지 않습니다.");
        require(!candidate || (candidate->owner_ == root_ && candidate->folder_.parent_path() == root_ / ".local/git"),
            "git_workspace_scope", "현재 저장소의 병합 후보가 아닙니다.");
        const storage::ProjectStore source(candidate ? candidate->folder_ : root_);
        storage::ProjectStore target(root_);
        materialiseMedia(model, info, root_, source, target, cancelled);
        return std::monostate {};
    } catch (const std::exception& value) { return detail::error(value); }
}

void GitRepository::requireAdvance(const BranchAdvance& advance) const
{
    require(oid(advance.expectedHead), "git_oid", "현재 브랜치의 정확한 커밋 식별자가 필요합니다.");
    const auto current = inspect();
    require(current.initialised && current.branch == advance.branch && current.head == advance.expectedHead,
        "stale_head", "브랜치·이전 커밋이 변경되었습니다. 다시 가져와 주세요.");
    require(current.savedSourceHash && current.savedSourceHash == current.committedSourceHash,
        "pull_working_changes", "커밋하지 않은 변경이 있습니다. 커밋하거나 변경을 취소한 뒤 내려받아 주세요.");
    require(hash(storage::detail::readText(root_ / "project.json")) == advance.expectedDocumentHash,
        "stale_document", "내려받기를 준비하는 동안 프로젝트 파일이 바뀌었습니다.");
    require(storage::detail::readText(root_ / ".gitattributes", 65536) == attributes && storage::detail::readText(root_ / ".gitignore", 65536) == ignores,
        "git_metadata_changed", "프로젝트의 Git·LFS 규칙이 변경되어 원본을 보존했습니다.");
}

void GitRepository::requireProjectTree(const std::string& commit, const project::Project& model, const std::function<bool()>& cancelled) const
{
    const auto info = readLayout();
    const auto run = [&](const std::vector<std::string>& arguments) { return checked(command(arguments, root_, info.adminDirectory, {}, cancelled)); };
    std::set<std::string> expected { "project.json", ".gitattributes", ".gitignore" };
    for (const auto& [digest, asset] : model.assets) {
        (void) asset;
        expected.insert("assets/" + digest + ".wav");
    }
    for (const auto& [id, plugin] : model.plugins) {
        (void) id;
        require(plugin.stateHash.has_value(), "plugin_snapshot_required", "받은 버전에 플러그인 전체 상태가 없습니다.");
        expected.insert("plugin-states/" + *plugin.stateHash + ".bin");
    }
    const auto tree = split(run({ "ls-tree", "-r", "--name-only", "-z", commit }), '\0');
    require(std::set<std::string>(tree.begin(), tree.end()) == expected, "git_workspace_tree", "지원하지 않는 파일이 포함된 커밋은 반영하지 않습니다.");
    require(run({ "show", commit + ":.gitattributes" }) == attributes && run({ "show", commit + ":.gitignore" }) == ignores,
        "git_metadata_changed", "받은 커밋의 Git·LFS 저장 규칙이 다릅니다.");
}

// Saves the new project first and then moves the branch, so an interruption leaves at worst the remote changes as
// uncommitted edits on the old commit, never a branch whose files silently revert it. A branch that moved in between
// gets its previous document back.
CommitResult GitRepository::advanceWorkspace(const BranchAdvance& advance, const std::string& commit, const project::Project& model,
    const std::function<bool()>& cancelled) const
{
    const auto info = readLayout();
    storage::ProjectStore store(root_);
    (void) stored(store.validateContent(model));
    const auto previous = stored(store.load());
    require(previous.documentHash == advance.expectedDocumentHash, "stale_document", "내려받기를 준비하는 동안 프로젝트 파일이 바뀌었습니다.");
    require(!cancelled || !cancelled(), "cancelled", "내려받기를 취소했습니다.");

    const auto label = "pull-" + commit.substr(0, 12);
    const auto saved = stored(store.save({ std::make_shared<const project::Project>(model), label, 0 }, advance.expectedDocumentHash)).documentHash;
    const auto branch = "refs/heads/" + advance.branch;
    const auto update = command({ "update-ref", "-m", "Ayotbi pull", branch, commit, advance.expectedHead }, root_, info.adminDirectory);
    if (!update.succeeded()) {
        // Read the ref even when the process outcome is unclear: the update may have happened.
        const auto actual = command({ "rev-parse", "--verify", "--quiet", branch }, root_, info.adminDirectory);
        if (!actual.succeeded() || trim(actual.output) != commit) {
            const auto restored = store.save({ std::make_shared<const project::Project>(previous.project), label + "-restore", 0 }, saved);
            require(std::holds_alternative<storage::SaveResult>(restored), "pull_restore",
                "브랜치를 옮기지 못했고 이전 프로젝트 파일도 되돌리지 못했습니다. 저장소 상태를 확인해주세요.");
            throw Failure("stale_head", "다른 작업이 브랜치를 먼저 바꿔 받은 버전을 반영하지 않았습니다. 작업본은 그대로입니다.");
        }
    }

    CommitResult result { commit, advance.branch, hash(canonical(model)), false, {} };
    const auto index = command({ "read-tree", commit }, root_, info.adminDirectory);
    if (index.succeeded()) result.indexSynchronized = true;
    else result.notice = "브랜치는 옮겼습니다. Git 색인은 다음 커밋 때 다시 맞춥니다.";
    return result;
}

storage::StoreResult<CommitResult> GitRepository::fastForward(const BranchAdvance& advance, const std::string& commit,
    const std::function<bool()>& cancelled) const
{
    try {
        require(oid(commit), "git_oid", "받은 커밋의 정확한 식별자가 필요합니다.");
        requireAdvance(advance);
        require(commit != advance.expectedHead, "git_up_to_date", "이미 원격과 같은 버전입니다.");
        const auto info = readLayout();
        const auto ancestor = command({ "merge-base", "--is-ancestor", advance.expectedHead, commit }, root_, info.adminDirectory, {}, cancelled);
        require(ancestor.succeeded(), "git_not_fast_forward", "받은 버전에 현재 브랜치의 커밋이 없습니다. 병합으로 반영해주세요.");

        const auto target = committedProject(commit, cancelled);
        requireProjectTree(commit, target.project, cancelled);
        storage::ProjectStore store(root_);
        materialiseMedia(target.project, info, root_, store, store, cancelled);
        return advanceWorkspace(advance, commit, target.project, cancelled);
    } catch (const std::exception& value) { return detail::error(value); }
}

storage::StoreResult<CommitResult> GitRepository::mergeIntoBranch(const BranchAdvance& advance, const MergeCandidate& candidate,
    const Author& author, const std::string& message, const std::function<bool()>& cancelled) const
{
    try {
        validateCommitText(author, message);
        const auto& request = candidate.request_;
        require(request.left.name == advance.branch && request.left.commit == advance.expectedHead,
            "git_merge_target", "현재 브랜치를 기준으로 만든 병합 후보가 아닙니다.");
        require(candidate.owner_ == root_ && candidate.folder_.parent_path() == root_ / ".local/git", "git_workspace_scope", "현재 저장소의 병합 후보가 아닙니다.");
        const auto info = readLayout();
        require(candidate.stored_.project.id == info.projectId, "git_project_mismatch", "다른 곡의 병합 후보는 반영할 수 없습니다.");
        for (const auto* ref : { &request.left, &request.right })
            require(stored(parentHead(ref->name)) == ref->commit, "stale_head", "부모가 변경되어 병합 후보를 다시 준비해야 합니다.");
        requireAdvance(advance);

        storage::ProjectStore source(candidate.folder_);
        const auto saved = stored(source.load());
        require(saved.documentHash == candidate.stored_.documentHash && saved.project == candidate.stored_.project,
            "stale_document", "실행 후보 검증 뒤 병합 문서가 바뀌었습니다.");
        const auto stage = temporary(root_ / ".local/git", "merge-commit-");
        Cleanup cleanup { stage };
        const auto object = writeCommitObject(saved.project, source, stage, info.adminDirectory, author, message,
            { request.left.commit, request.right.commit }, cancelled, {}, &cleanup.preserve);

        storage::ProjectStore target(root_);
        materialiseMedia(saved.project, info, root_, source, target, cancelled);
        return advanceWorkspace(advance, object.commit, saved.project, cancelled);
    } catch (const std::exception& value) { return detail::error(value); }
}

}
