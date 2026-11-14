#include "GitInternal.h"
#include "storage/FileIO.h"
#include <nlohmann/json.hpp>
#include <limits>

namespace ayotbi::version {
namespace {
namespace fs = std::filesystem;
using Json = nlohmann::json;
using namespace detail;
struct Worktree { fs::path folder; std::string branch; };

std::vector<Worktree> readWorktrees(const std::string& output)
{
    std::vector<Worktree> result; Worktree entry;
    for (const auto& field : split(output, '\0')) {
        if (field.empty()) { if (!entry.folder.empty()) result.push_back(std::move(entry)); entry = {}; }
        else if (field.starts_with("worktree ")) entry.folder = fs::weakly_canonical(path(field.substr(9)));
        else if (field.starts_with("branch refs/heads/")) entry.branch = field.substr(18);
    }
    if (!entry.folder.empty()) result.push_back(std::move(entry));
    return result;
}
void directories(const fs::path& primary)
{
    for (const auto* relative : { ".local", ".local/git", ".local/staging", ".local/workspaces" }) storage::detail::ensureDirectory(primary / relative);
}
void metadata(const fs::path& root, const char* name, const std::string& text)
{
    const auto file = root / name; storage::detail::rejectSymlink(file);
    require(!fs::exists(file) || storage::detail::readText(file) == text, "git_workspace_modified", "준비 중인 후보 파일이 외부에서 변경되었습니다. 원본을 보존했습니다.");
    if (!fs::exists(file)) storage::detail::atomicWrite(root / ".local/staging", file, text);
}
fs::path linkedAdmin(const fs::path& folder, const RepositoryLayout& info)
{
    const auto gitfile = trim(storage::detail::readText(folder / ".git", 8192));
    require(gitfile.starts_with("gitdir: "), "git_workspace_link", "후보의 Git 연결 형식이 유효하지 않습니다.");
    auto admin = path(gitfile.substr(8)); if (admin.is_relative()) admin = folder / admin; admin = fs::weakly_canonical(admin);
    require(admin.parent_path() == info.commonDirectory / "worktrees" && fs::is_directory(admin), "git_workspace_scope", "다른 저장소의 작업 공간은 수정하지 않습니다.");
    require(fs::weakly_canonical(path(trim(storage::detail::readText(admin / "gitdir", 8192)))) == fs::weakly_canonical(folder / ".git"),
        "git_workspace_link", "후보의 Git 역방향 연결이 다릅니다.");
    return admin;
}
}

void detail::validateBranchText(const std::string& name)
{
    require(!name.empty() && name.size() <= 200 && name.front() != '-' && name != "HEAD" && name.find('\0') == std::string::npos,
        "git_branch_name", "브랜치 이름은 1~200바이트이며 대시로 시작하거나 HEAD일 수 없습니다.");
    try { (void) Json(name).dump(); } catch (const Json::exception&) { throw Failure("git_branch_name", "브랜치 이름은 올바른 UTF-8이어야 합니다."); }
}

storage::StoreResult<std::vector<BranchInfo>> GitRepository::branches(int limit) const
{
    try {
        require(limit >= 1 && limit <= 1000, "git_branch_limit", "브랜치 목록은 한 번에 1~1000개까지 조회합니다."); const auto info = readLayout();
        const auto worktrees = readWorktrees(checked(command({ "worktree", "list", "--porcelain", "-z" }, root_, info.adminDirectory)));
        const auto output = checked(command({ "for-each-ref", "--count=" + std::to_string(limit), "--format=%(refname)%00%(objectname)", "refs/heads/" }, root_, info.adminDirectory));
        std::vector<BranchInfo> result;
        for (const auto& line : split(trim(output), '\n')) {
            const auto fields = split(line, '\0'); require(fields.size() == 2 && fields[0].starts_with("refs/heads/") && oid(fields[1]), "git_branch_list", "브랜치 목록 형식이 유효하지 않습니다.");
            BranchInfo entry { fields[0].substr(11), fields[1], {}, false };
            for (const auto& worktree : worktrees) if (worktree.branch == entry.name) {
                require(!entry.workspace, "git_branch_multiple_workspaces", "같은 브랜치를 여러 작업 공간이 사용하고 있어 자동 선택하지 않았습니다."); entry.workspace = worktree.folder;
                const auto candidate = GitRepository(worktree.folder, tools_).layout();
                if (const auto* layout = std::get_if<RepositoryLayout>(&candidate)) entry.managedWorkspace = layout->commonDirectory == info.commonDirectory;
            }
            result.push_back(std::move(entry));
        }
        return result;
    } catch (const std::exception& value) { return detail::error(value); }
}

storage::StoreResult<BranchInfo> GitRepository::createBranch(const BranchCreateRequest& request)
{
    try {
        validateBranchText(request.name); const auto info = readLayout(); directories(info.primaryRoot);
        storage::detail::FileLock lock(info.primaryRoot / ".local/git/workspaces.lock");
        const auto current = inspect(); require(current.head && current.branch == request.sourceBranch && current.head == request.expectedHead,
            "stale_head", "분기 기준 브랜치·커밋이 변경되었습니다. 목록을 다시 확인해주세요.");
        checked(command({ "check-ref-format", "refs/heads/" + request.name }, root_, info.adminDirectory));
        const auto start = request.startCommit.value_or(request.expectedHead);
        (void) committedProject(start);
        if (start != request.expectedHead) {
            const auto ancestor = command({ "merge-base", "--is-ancestor", start, request.expectedHead }, root_, info.adminDirectory);
            require(ancestor.succeeded(), "git_history_scope", "현재 브랜치 이력의 커밋에서만 이전 버전을 분기할 수 있습니다.");
        }

        createRef(request.name, start, { { request.sourceBranch, request.expectedHead } }, {});
        return BranchInfo { request.name, start, {}, false };
    } catch (const std::exception& value) { return detail::error(value); }
}

storage::StoreResult<std::string> GitRepository::branchHead(const std::string& name) const
{
    try {
        validateBranchText(name); const auto info = readLayout();
        checked(command({ "check-ref-format", "refs/heads/" + name }, root_, info.adminDirectory));
        const auto head = trim(checked(command({ "rev-parse", "--verify", "refs/heads/" + name + "^{commit}" }, root_, info.adminDirectory)));
        require(oid(head), "git_oid", "브랜치의 커밋 식별자가 유효하지 않습니다."); return head;
    } catch (const std::exception& value) { return detail::error(value); }
}

storage::StoreResult<WorkspaceCandidate> GitRepository::prepareWorkspace(const std::string& branch, const std::string& expectedHead,
    const std::function<bool()>& cancelled, const std::function<void(WorkspaceStage)>& observer) const
{
    try {
        validateBranchText(branch); require(oid(expectedHead), "git_oid", "대상 브랜치의 정확한 커밋 식별자가 필요합니다.");
        const auto info = readLayout(); directories(info.primaryRoot); storage::detail::FileLock lock(info.primaryRoot / ".local/git/workspaces.lock");
        const auto run = [&](const std::vector<std::string>& args) { return checked(command(args, root_, info.adminDirectory, {}, cancelled)); };
        (void) run({ "check-ref-format", "refs/heads/" + branch });
        const auto ref = "refs/heads/" + branch;
        require(trim(run({ "rev-parse", "--verify", ref + "^{commit}" })) == expectedHead, "stale_head", "대상 브랜치가 변경되었습니다. 후보를 새로 확인해주세요.");
        const auto worktrees = readWorktrees(run({ "worktree", "list", "--porcelain", "-z" }));
        const auto key = "branch-" + hash(branch); const auto ownedFolder = info.primaryRoot / ".local/workspaces" / key;
        const auto journalPath = info.primaryRoot / ".local/git" / ("workspace-" + hash(branch) + ".json");
        std::optional<fs::path> registered;
        for (const auto& entry : worktrees) if (entry.branch == branch) {
            require(!registered, "git_branch_multiple_workspaces", "같은 브랜치의 작업 공간을 하나로 결정할 수 없습니다."); registered = entry.folder;
        }
        bool created = false;
        if (registered) {
            const auto owner = *registered / ".local/ayotbi-workspace.json";
            if (*registered == info.primaryRoot || (fs::exists(owner) && Json::parse(storage::detail::readText(owner, 8192)).value("state", "") == "ready")) {
                GitRepository target(*registered, tools_); const auto layout = stored(target.layout());
                require(layout.commonDirectory == info.commonDirectory, "git_workspace_scope", "다른 프로젝트의 작업 공간은 열지 않습니다.");
                auto saved = stored(storage::ProjectStore(*registered).load()); require(saved.project.id == info.projectId, "git_project_mismatch", "브랜치 작업 공간의 프로젝트 식별자가 다릅니다.");
                require(trim(run({ "rev-parse", "--verify", ref + "^{commit}" })) == expectedHead, "stale_head", "검사 중 대상 브랜치가 변경되었습니다.");
                return WorkspaceCandidate { *registered, info.primaryRoot, std::move(saved), branch, expectedHead, false };
            }
            require(*registered == ownedFolder && fs::exists(journalPath), "git_workspace_unmanaged", "외부 또는 소유를 확인할 수 없는 작업 공간을 보존했습니다.");
        } else require(!fs::exists(ownedFolder), "git_workspace_exists", "같은 이름의 기존 폴더를 보존했습니다. Git 작업 공간 연결을 확인해주세요.");

        const Json journal { { "version", 1 }, { "projectId", info.projectId }, { "branch", branch }, { "commit", expectedHead }, { "workspace", key } };
        if (fs::exists(journalPath)) require(Json::parse(storage::detail::readText(journalPath, 8192)) == journal,
            "git_workspace_stale", "미완료 후보의 분기 기준이 달라졌습니다. 후보를 보존했으며 자동 덮어쓰기를 거절했습니다.");
        else storage::detail::atomicWrite(info.primaryRoot / ".local/staging", journalPath, journal.dump(2));
        if (!registered) {
            (void) run({ "worktree", "add", "--no-checkout", utf8(ownedFolder), branch }); registered = ownedFolder; created = true;
        }
        const auto admin = linkedAdmin(ownedFolder, info);
        const auto ownerPath = ownedFolder / ".local/ayotbi-workspace.json";
        storage::detail::ensureDirectory(ownedFolder / ".local"); storage::detail::ensureDirectory(ownedFolder / ".local/staging");
        Json owner { { "version", 1 }, { "state", "preparing" }, { "projectId", info.projectId }, { "branch", branch },
            { "creationCommit", expectedHead }, { "adminName", utf8(admin.filename()) } };
        if (fs::exists(ownerPath)) require(Json::parse(storage::detail::readText(ownerPath, 8192)) == owner, "git_workspace_stale", "기존 후보의 상태가 달라 자동으로 변경하지 않았습니다.");
        else storage::detail::atomicWrite(ownedFolder / ".local/staging", ownerPath, owner.dump(2));
        if (observer) observer(WorkspaceStage::registered);

        const auto committed = committedProject(expectedHead, cancelled); const auto source = canonical(committed.project);
        const auto targetRun = [&](const std::vector<std::string>& args) { return checked(command(args, ownedFolder, admin, {}, cancelled)); };
        std::map<std::string, std::pair<storage::ContentKind, std::string>> contents;
        for (const auto& [digest, asset] : committed.project.assets) { (void) asset; contents.emplace("assets/" + digest + ".wav", std::pair { storage::ContentKind::audio, digest }); }
        for (const auto& [id, plugin] : committed.project.plugins) {
            (void) id; require(plugin.stateHash.has_value(), "plugin_snapshot_required", "대상 커밋에 플러그인 전체 상태가 없습니다.");
            const auto& digest = *plugin.stateHash; contents.emplace("plugin-states/" + digest + ".bin", std::pair { storage::ContentKind::pluginState, digest });
        }
        std::set<std::string> expected { "project.json", ".gitattributes", ".gitignore" };
        for (const auto& [name, content] : contents) { (void) content; expected.insert(name); }
        const auto tree = split(run({ "ls-tree", "-r", "--name-only", "-z", expectedHead }), '\0');
        require(std::set<std::string>(tree.begin(), tree.end()) == expected, "git_workspace_tree", "지원하지 않는 파일이 포함된 커밋을 후보로 열지 않았습니다.");
        require(run({ "show", expectedHead + ":.gitattributes" }) == attributes && run({ "show", expectedHead + ":.gitignore" }) == ignores,
            "git_metadata_changed", "대상 커밋의 Git·LFS 저장 규칙이 다릅니다.");
        // A preparing workspace has never been active. Only its declared files
        // may be resumed; a ready workspace always keeps its own saved draft.
        for (const auto* directory : { "assets", "plugin-states" }) if (fs::exists(ownedFolder / directory)) {
            storage::detail::rejectSymlink(ownedFolder / directory);
            for (const auto& entry : fs::directory_iterator(ownedFolder / directory)) require(expected.contains(std::string(directory) + "/" + utf8(entry.path().filename())),
                "git_workspace_modified", "후보에 선언하지 않은 파일이 있어 원본을 보존했습니다.");
        }
        for (const auto& entry : fs::directory_iterator(ownedFolder)) require(expected.contains(utf8(entry.path().filename()))
            || entry.path().filename() == ".git" || entry.path().filename() == ".local" || entry.path().filename() == "assets" || entry.path().filename() == "plugin-states",
            "git_workspace_modified", "준비 중인 후보에 다른 파일이 있어 자동 변경을 거절했습니다.");
        storage::ProjectStore target(ownedFolder), currentStore(root_), primaryStore(info.primaryRoot);
        std::map<std::string, fs::path> sources; std::set<std::string> emptyStates; std::uintmax_t bytes = 0;
        for (const auto& [name, content] : contents) {
            const auto& [kind, digest] = content;
            const auto pointer = run({ "show", expectedHead + ":" + name });
            if (pointer.empty()) {
                require(kind == storage::ContentKind::pluginState && digest == hash(""), "lfs_pointer", "빈 바이너리의 종류·해시가 올바르지 않습니다.");
                require(stored(target.importPluginState({})) == digest, "content_hash_mismatch", "빈 상태의 해시가 다릅니다."); emptyStates.insert(name); continue;
            }
            auto input = info.commonDirectory / "lfs/objects" / digest.substr(0, 2) / digest.substr(2, 2) / digest;
            if (!fs::exists(input)) input = currentStore.contentPath(kind, digest);
            if (!fs::exists(input)) input = primaryStore.contentPath(kind, digest);
            storage::detail::requireRegularFile(input); const auto size = fs::file_size(input);
            require(size <= std::numeric_limits<std::uintmax_t>::max() - bytes, "git_disk_space", "후보 파일 크기를 표현할 수 없습니다."); bytes += size; sources.emplace(name, input);
            require((size == 0 && pointer.empty()) || pointer == "version https://git-lfs.github.com/spec/v1\noid sha256:" + digest + "\nsize " + std::to_string(size) + "\n",
                "lfs_pointer", "대상 커밋의 LFS 포인터·크기가 다릅니다.");
        }
        require(fs::space(ownedFolder).available > bytes + 256ULL * 1024 * 1024, "git_disk_space", "브랜치 후보를 만들 디스크 여유가 부족합니다.");
        for (const auto& [name, content] : contents) {
            if (emptyStates.contains(name)) continue;
            const auto digest = stored(target.importContent(content.first, sources.at(name), cancelled));
            require(digest == content.second, "content_hash_mismatch", "대상 음원·상태가 커밋의 해시와 다릅니다.");
        }
        metadata(ownedFolder, ".gitattributes", attributes); metadata(ownedFolder, ".gitignore", ignores);
        if (fs::exists(ownedFolder / ".local/save-journal.json")) (void) stored(target.load());
        const auto document = ownedFolder / "project.json"; const auto previous = fingerprint(document);
        require(!previous || storage::detail::readText(document) == source, "git_workspace_modified", "미완료 후보의 프로젝트를 다른 작업이 변경했습니다. 해당 편집을 보존했습니다.");
        stored(target.save({ std::make_shared<const project::Project>(committed.project), "workspace-" + hash(branch).substr(0, 32), 0 }, previous));
        if (fs::exists(admin / "index")) {
            const auto diff = command({ "diff-index", "--cached", "--quiet", expectedHead, "--" }, ownedFolder, admin, {}, cancelled);
            require(diff.succeeded(), "git_workspace_index", "미완료 후보의 Git 색인이 변경되었습니다. 기존 색인을 보존했습니다.");
        }
        (void) targetRun({ "read-tree", expectedHead });
        if (observer) observer(WorkspaceStage::contentReady);
        auto loaded = stored(target.load());
        require(trim(run({ "rev-parse", "--verify", ref + "^{commit}" })) == expectedHead, "stale_head", "후보 준비 중 브랜치가 변경되어 활성화하지 않았습니다.");
        owner["state"] = "ready"; storage::detail::atomicWrite(ownedFolder / ".local/staging", ownerPath, owner.dump(2));
        storage::detail::removeFile(journalPath); if (observer) observer(WorkspaceStage::ready);
        return WorkspaceCandidate { ownedFolder, info.primaryRoot, std::move(loaded), branch, expectedHead, created };
    } catch (const std::exception& value) { return detail::error(value); }
}

storage::StoreResult<std::monostate> GitRepository::activateWorkspace(const WorkspaceCandidate& candidate, const std::function<bool()>& cancelled) const
{
    try {
        require(!cancelled || !cancelled(), "cancelled", "브랜치 활성화를 취소했습니다.");
        const auto info = readLayout(); const auto target = stored(GitRepository(candidate.folder, tools_).layout());
        require(info.commonDirectory == target.commonDirectory && candidate.primaryRoot == info.primaryRoot && candidate.stored.project.id == info.projectId,
            "git_workspace_scope", "다른 프로젝트의 후보를 활성화할 수 없습니다.");
        storage::detail::FileLock targetLock(candidate.folder / ".local/write.lock");
        storage::detail::FileLock activeLock(info.primaryRoot / ".local/git/active.lock");
        const auto text = storage::detail::readText(candidate.folder / "project.json");
        require(hash(text) == candidate.stored.documentHash, "stale_document", "실행 후보 준비 후 대상 프로젝트가 변경되었습니다.");
        const auto parsed = project::readProjectJson(text);
        require(std::holds_alternative<project::Project>(parsed) && std::get<project::Project>(parsed) == candidate.stored.project,
            "git_workspace_model", "실행 후보 모델이 검증한 작업 파일과 다릅니다.");
        (void) stored(storage::ProjectStore(candidate.folder).validateContent(candidate.stored.project));
        const auto actual = trim(checked(command({ "rev-parse", "--verify", "refs/heads/" + candidate.branch + "^{commit}" }, root_, info.adminDirectory, {}, cancelled)));
        require(actual == candidate.expectedHead, "stale_head", "실행 후보 준비 후 브랜치가 변경되었습니다.");
        const auto branch = trim(storage::detail::readText(target.adminDirectory / "HEAD", 8192));
        require(branch == "ref: refs/heads/" + candidate.branch, "git_workspace_branch", "후보의 현재 브랜치가 변경되었습니다.");
        const auto key = candidate.folder == info.primaryRoot ? "" : utf8(candidate.folder.filename());
        require(key.empty() || (candidate.folder.parent_path() == info.primaryRoot / ".local/workspaces" && key == "branch-" + hash(candidate.branch)),
            "git_workspace_scope", "소유한 브랜치 작업 공간만 활성 위치로 저장합니다.");
        const Json bookmark { { "version", 1 }, { "projectId", info.projectId }, { "branch", candidate.branch }, { "workspace", key } };
        require(!cancelled || !cancelled(), "cancelled", "브랜치 활성화를 취소했습니다.");
        storage::detail::atomicWrite(info.primaryRoot / ".local/staging", info.primaryRoot / ".local/active-workspace.json", bookmark.dump(2));
        return std::monostate {};
    } catch (const std::exception& value) { return detail::error(value); }
}

storage::StoreResult<fs::path> GitRepository::activeWorkspace() const
{
    try {
        const auto info = readLayout(); if (info.linked) return root_;
        const auto file = info.primaryRoot / ".local/active-workspace.json"; storage::detail::rejectSymlink(file); if (!fs::exists(file)) return root_;
        const auto bookmark = Json::parse(storage::detail::readText(file, 8192));
        require(bookmark.at("version") == 1 && bookmark.at("projectId") == info.projectId, "git_workspace_bookmark", "활성 작업 공간 정보가 유효하지 않습니다.");
        const auto branch = bookmark.at("branch").get<std::string>(), key = bookmark.at("workspace").get<std::string>(); validateBranchText(branch);
        require(key.empty() || key == "branch-" + hash(branch), "git_workspace_scope", "활성 작업 공간의 경로가 유효하지 않습니다.");
        const auto target = key.empty() ? root_ : info.primaryRoot / ".local/workspaces" / key;
        const auto layout = stored(GitRepository(target, tools_).layout());
        require(layout.commonDirectory == info.commonDirectory && trim(storage::detail::readText(layout.adminDirectory / "HEAD", 8192)) == "ref: refs/heads/" + branch,
            "git_workspace_branch", "활성 작업 공간의 Git 연결·브랜치가 다릅니다. 원본을 보존했습니다.");
        return target;
    } catch (const std::exception& value) { return detail::error(value); }
}

}
