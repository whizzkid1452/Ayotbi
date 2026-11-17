#include "GitInternal.h"
#include "storage/FileIO.h"

#include <limits>
#include <set>

namespace ayotbi::version {
namespace {

using namespace detail;

std::vector<project::MusicChange> changesBetween(const project::Project& before, const project::Project& after)
{
    auto result = project::diffMusicProjects(before, after);
    if (const auto* issues = std::get_if<project::ValidationIssues>(&result))
        throw Failure("git_diff", issues->front().message);
    return std::get<std::vector<project::MusicChange>>(std::move(result));
}

}

bool detail::remoteParent(const std::string& name)
{
    return name.starts_with("refs/remotes/ayotbi/");
}

std::string detail::parentRef(const std::string& name)
{
    return remoteParent(name) ? name : "refs/heads/" + name;
}

void detail::materialiseMedia(const project::Project& model, const RepositoryLayout& layout, const fs::path& root,
    const storage::ProjectStore& source, storage::ProjectStore& target, const std::function<bool()>& cancelled)
{
    using Kind = storage::ContentKind;
    std::set<std::pair<Kind, std::string>> media;
    for (const auto& [digest, asset] : model.assets) {
        (void) asset;
        media.emplace(Kind::audio, digest);
    }
    for (const auto& [id, plugin] : model.plugins) {
        (void) id;
        require(plugin.stateHash.has_value(), "plugin_snapshot_required", "병합할 버전에 플러그인 전체 상태가 없습니다.");
        media.emplace(Kind::pluginState, *plugin.stateHash);
    }

    std::uintmax_t bytes = 0;
    std::map<std::pair<Kind, std::string>, fs::path> inputs;
    for (const auto& [kind, digest] : media) {
        if (kind == Kind::pluginState && digest == hash("")) continue;

        auto input = layout.commonDirectory / "lfs/objects" / digest.substr(0, 2) / digest.substr(2, 2) / digest;
        if (!fs::exists(input)) input = source.contentPath(kind, digest);
        require(fs::exists(input), "merge_media_missing", "병합 후보의 음원 또는 플러그인 상태를 찾을 수 없습니다: " + digest);
        storage::detail::requireRegularFile(input);

        const auto size = fs::file_size(input);
        require(size <= std::numeric_limits<std::uintmax_t>::max() - bytes, "git_disk_space", "병합 미디어 크기 합계를 표현할 수 없습니다.");
        bytes += size;
        inputs.emplace(std::pair { kind, digest }, input);
    }
    constexpr auto reserve = 256ULL * 1024 * 1024;
    require(bytes < std::numeric_limits<std::uintmax_t>::max() - reserve && fs::space(root).available > bytes + reserve,
        "git_disk_space", "병합 후보를 만들 디스크 여유가 부족합니다.");

    for (const auto& [kind, digest] : media) {
        require(!cancelled || !cancelled(), "cancelled", "병합 미디어 준비를 취소했습니다.");
        const auto input = inputs.find({ kind, digest });
        const auto copied = input == inputs.end() ? stored(target.importPluginState({})) : stored(target.importContent(kind, input->second, cancelled));
        require(copied == digest, "content_hash_mismatch", "병합 후보의 미디어 해시가 커밋의 선언과 다릅니다.");
    }
}

MergeCandidate::MergeCandidate(fs::path owner, fs::path folder, MergeRequest request, storage::StoredProject stored)
    : owner_(std::move(owner)), folder_(std::move(folder)), request_(std::move(request)), stored_(std::move(stored)) {}

MergeCandidate::~MergeCandidate()
{
    std::error_code ignored;
    fs::remove_all(folder_, ignored);
}

void GitRepository::createRef(const std::string& name, const std::string& commit, const std::vector<BranchRef>& expected,
    const std::function<bool()>& cancelled) const
{
    const auto info = readLayout();
    validateBranchText(name);
    checked(command({ "check-ref-format", "refs/heads/" + name }, root_, info.adminDirectory));
    require(oid(commit), "git_oid", "새 브랜치의 정확한 커밋 식별자가 필요합니다.");

    std::set<std::string> refs { name };
    std::string transaction;
    const auto field = [&](const std::string& value) { transaction += value; transaction += '\0'; };
    field("start");
    for (const auto& source : expected) {
        if (!remoteParent(source.name)) validateBranchText(source.name);
        checked(command({ "check-ref-format", parentRef(source.name) }, root_, info.adminDirectory));
        require(refs.insert(source.name).second && oid(source.commit), "git_branch_binding", "서로 다른 브랜치와 정확한 이전 커밋이 필요합니다.");

        field("option no-deref");
        field("verify " + parentRef(source.name));
        field(source.commit);
    }
    field("option no-deref");
    field("create refs/heads/" + name);
    field(commit);
    field("prepare");
    field("commit");

    const auto stage = temporary(root_ / ".local/git", "refs-");
    Cleanup cleanup { stage };
    const auto input = stage / "transaction";
    storage::detail::atomicWrite(stage, input, transaction);

    // Once dispatched, read the resulting ref even if process status is ambiguous.
    require(!cancelled || !cancelled(), "cancelled", "브랜치 공개를 취소했습니다.");
    const auto update = command({ "update-ref", "-m", "Ayotbi checked branch", "--stdin", "-z" }, root_, info.adminDirectory,
        {}, {}, false, 4 * 1024 * 1024, input);
    if (update.succeeded()) return;

    const auto actual = command({ "rev-parse", "--verify", "--quiet", "refs/heads/" + name }, root_, info.adminDirectory);
    if (actual.succeeded()) {
        const bool uncertain = update.started && (!update.stopped || update.timedOut || update.controlFailed || update.outputLimited);
        if (uncertain && trim(actual.output) == commit) return;
        throw Failure("git_branch_exists", "결과 브랜치가 이미 있습니다. 기존 브랜치는 보존했습니다.");
    }
    for (const auto& source : expected) {
        const auto current = parentHead(source.name);
        if (const auto* value = std::get_if<std::string>(&current); value && *value != source.commit)
            throw Failure("stale_head", "부모 브랜치가 변경되었습니다. 결과를 공개하지 않았습니다.");
    }
    checked(update, &cleanup.preserve);
}

storage::StoreResult<VersionComparison> GitRepository::compareWorkingVersion(const std::string& base,
    const project::Project& current, const std::function<bool()>& cancelled) const
{
    try {
        const auto original = committedProject(base, cancelled);
        return VersionComparison { base, "Working copy", changesBetween(original.project, current) };
    } catch (const std::exception& error) {
        return detail::error(error);
    }
}

storage::StoreResult<project::Project> GitRepository::committedModel(const std::string& commit) const
{
    try { return committedProject(commit).project; } catch (const std::exception& error) { return detail::error(error); }
}

storage::StoreResult<VersionComparison> GitRepository::compareVersions(const std::string& before, const std::string& after,
    const std::function<bool()>& cancelled) const
{
    try {
        const auto original = committedProject(before, cancelled);
        const auto modified = committedProject(after, cancelled);
        return VersionComparison { before, after, changesBetween(original.project, modified.project) };
    } catch (const std::exception& error) { return detail::error(error); }
}

storage::StoreResult<MergePreview> GitRepository::previewMerge(const MergeRequest& request, const std::function<bool()>& cancelled) const
{
    try {
        require(request.left.name != request.right.name && request.left.commit != request.right.commit,
            "git_merge_same", "서로 다른 커밋을 가리키는 두 브랜치를 선택해주세요.");
        require(oid(request.left.commit) && oid(request.right.commit), "git_oid", "두 부모의 정확한 커밋 식별자가 필요합니다.");
        for (const auto* ref : { &request.left, &request.right })
            require(stored(parentHead(ref->name)) == ref->commit, "stale_head", "부모 브랜치가 변경되었습니다. 비교를 새로 시작해주세요.");

        const auto info = readLayout();
        const auto bases = command({ "merge-base", "--all", request.left.commit, request.right.commit }, root_, info.adminDirectory, {}, cancelled);
        require(!(bases.started && bases.stopped && bases.exitCode == 1 && !bases.cancelled && !bases.timedOut && !bases.outputLimited && !bases.controlFailed),
            "git_merge_base", "두 브랜치의 공통 기준 커밋이 없습니다.");
        const auto base = trim(checked(bases));
        require(oid(base), "git_merge_base", "공통 기준 커밋이 여러 개여서 자동으로 선택하지 않았습니다.");
        require(base != request.right.commit, "git_already_merged", "상대 커밋은 현재 이력에 이미 포함되어 있습니다.");

        auto original = committedProject(base, cancelled);
        auto left = committedProject(request.left.commit, cancelled);
        auto right = committedProject(request.right.commit, cancelled);
        auto result = project::mergeProjects(original.project, left.project, right.project, request.resolutions);
        auto changes = changesBetween(left.project, result.project ? *result.project : right.project);
        return MergePreview { request, base, std::move(result), std::move(changes) };
    } catch (const std::exception& error) { return detail::error(error); }
}

storage::StoreResult<std::shared_ptr<const MergeCandidate>> GitRepository::prepareMerge(const MergeRequest& request,
    const std::function<bool()>& cancelled) const
{
    try {
        auto preview = stored(previewMerge(request, cancelled));
        if (!preview.result.project) return storage::StoreError { "merge_conflicts", "병합 충돌과 무결성 오류를 먼저 해결해주세요.", std::move(preview.result.issues) };

        const auto info = readLayout();
        const auto folder = temporary(root_ / ".local/git", "merge-candidate-");
        Cleanup cleanup { folder };
        storage::ProjectStore source(root_), target(folder);
        auto& model = *preview.result.project;
        materialiseMedia(model, info, folder, source, target, cancelled);

        require(!cancelled || !cancelled(), "cancelled", "병합 후보 준비를 취소했습니다.");
        const auto saved = stored(target.save({ std::make_shared<const project::Project>(model), "merge-candidate", 0 }, {}));
        auto candidate = std::shared_ptr<const MergeCandidate>(new MergeCandidate(root_, folder, request, { std::move(model), saved.documentHash, false }));
        cleanup.preserve = true;
        return candidate;
    } catch (const std::exception& error) { return detail::error(error); }
}

storage::StoreResult<CommitResult> GitRepository::publishMerge(const MergeCandidate& candidate, const std::string& resultBranch,
    const Author& author, const std::string& message, const std::function<bool()>& cancelled, const std::function<void(CommitStage)>& observer) const
{
    std::optional<CommitResult> published;
    try {
        validateCommitText(author, message);
        validateBranchText(resultBranch);
        require(resultBranch != candidate.request_.left.name && resultBranch != candidate.request_.right.name,
            "git_branch_exists", "기존 부모와 다른 새 결과 브랜치 이름을 입력해주세요.");
        require(candidate.owner_ == root_ && candidate.folder_.parent_path() == root_ / ".local/git", "git_workspace_scope", "현재 저장소의 병합 후보가 아닙니다.");

        const auto info = readLayout();
        require(candidate.stored_.project.id == info.projectId, "git_project_mismatch", "다른 곡의 병합 후보는 공개할 수 없습니다.");
        checked(command({ "check-ref-format", "refs/heads/" + resultBranch }, root_, info.adminDirectory));
        for (const auto* ref : { &candidate.request_.left, &candidate.request_.right })
            require(stored(parentHead(ref->name)) == ref->commit, "stale_head", "부모 브랜치가 변경되어 후보를 다시 준비해야 합니다.");

        storage::ProjectStore store(candidate.folder_);
        const auto saved = stored(store.load());
        storage::detail::FileLock lock(candidate.folder_ / ".local/write.lock");
        require(saved.documentHash == candidate.stored_.documentHash && saved.project == candidate.stored_.project
            && hash(storage::detail::readText(candidate.folder_ / "project.json")) == candidate.stored_.documentHash,
            "stale_document", "실행 후보 검증 뒤 병합 문서가 바뀌었습니다.");

        const auto stage = temporary(root_ / ".local/git", "merge-commit-");
        Cleanup cleanup { stage };
        const auto object = writeCommitObject(saved.project, store, stage, info.adminDirectory, author, message,
            { candidate.request_.left.commit, candidate.request_.right.commit }, cancelled, observer, &cleanup.preserve);
        require(hash(storage::detail::readText(candidate.folder_ / "project.json")) == candidate.stored_.documentHash,
            "stale_document", "공개 전 병합 문서가 바뀌었습니다.");

        createRef(resultBranch, object.commit, { candidate.request_.left, candidate.request_.right }, cancelled);
        published = CommitResult { object.commit, resultBranch, object.sourceHash, false, "두 부모를 가진 결과 브랜치를 만들었습니다. 원래 브랜치·편집은 보존했습니다." };
        if (observer) observer(CommitStage::refUpdated);
        return *published;
    } catch (const std::exception& error) {
        if (published) {
            published->notice += " 후속 처리: " + std::string(error.what());
            return *published;
        }
        return detail::error(error);
    }
}

}
