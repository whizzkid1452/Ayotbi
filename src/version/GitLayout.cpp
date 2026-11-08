#include "GitInternal.h"
#include "storage/FileIO.h"
#include <nlohmann/json.hpp>

namespace ayotbi::version {
namespace {
namespace fs = std::filesystem;
using Json = nlohmann::json;
using namespace detail;

Json marker(const fs::path& file)
{
    require(fs::exists(file), "git_unmanaged", "앱이 관리하는 프로젝트·작업 공간이 아닙니다. 기존 Git 자료를 보존했습니다.");
    return Json::parse(storage::detail::readText(file, 8192));
}
}

RepositoryLayout GitRepository::readLayout() const
{
    using namespace detail;
    const auto git = root_ / ".git"; storage::detail::rejectSymlink(git);
    require(fs::exists(git), "git_not_initialised", "먼저 프로젝트 버전 저장소를 초기화해주세요.");
    RepositoryLayout result;
    if (fs::is_directory(git)) { result.primaryRoot = root_; result.commonDirectory = git; result.adminDirectory = git; }
    else {
        storage::detail::requireRegularFile(git); const auto reference = trim(storage::detail::readText(git, 8192));
        require(reference.starts_with("gitdir: "), "git_workspace_link", "Git 작업 공간 연결 형식이 유효하지 않습니다.");
        auto directory = path(reference.substr(8)); if (directory.is_relative()) directory = root_ / directory;
        storage::detail::rejectSymlink(directory); result.adminDirectory = fs::weakly_canonical(directory);
        require(fs::is_directory(result.adminDirectory), "git_workspace_link", "Git 작업 공간 연결을 찾지 못했습니다. 이동했다면 Git 연결 복구가 필요합니다.");
        const auto common = path(trim(storage::detail::readText(result.adminDirectory / "commondir", 8192)));
        result.commonDirectory = fs::weakly_canonical(common.is_absolute() ? common : result.adminDirectory / common);
        result.primaryRoot = result.commonDirectory.parent_path(); result.linked = true;
        require(result.commonDirectory.filename() == ".git" && result.adminDirectory.parent_path() == result.commonDirectory / "worktrees"
            && root_.parent_path() == result.primaryRoot / ".local/workspaces", "git_workspace_scope", "프로젝트가 소유한 브랜치 작업 공간만 열 수 있습니다.");
        const auto owner = marker(root_ / ".local/ayotbi-workspace.json");
        require(owner.at("version") == 1 && owner.at("state") == "ready" && owner.at("branch").is_string(), "git_workspace_pending", "완료되지 않은 작업 공간을 보존했습니다. 후보 준비를 다시 실행해주세요.");
        const auto branch = owner.at("branch").get<std::string>();
        require(root_.filename() == "branch-" + hash(branch) && owner.at("adminName") == utf8(result.adminDirectory.filename()),
            "git_workspace_scope", "작업 공간의 소유·이름 정보가 다릅니다.");
        require(trim(storage::detail::readText(result.adminDirectory / "HEAD", 8192)) == "ref: refs/heads/" + branch,
            "git_workspace_branch", "작업 공간의 브랜치가 외부에서 변경되었습니다. 원래 작업 파일을 보존했습니다.");
        const auto backlink = path(trim(storage::detail::readText(result.adminDirectory / "gitdir", 8192)));
        require(fs::weakly_canonical(backlink) == fs::weakly_canonical(git), "git_workspace_link", "작업 공간의 Git 역방향 연결이 다릅니다.");
        result.projectId = owner.at("projectId").get<std::string>();
    }
    storage::detail::rejectSymlink(result.commonDirectory);
    const auto project = marker(result.commonDirectory / "ayotbi-project.json");
    require(project.at("version") == 1 && project.at("objectFormat") == "sha1" && project.at("projectId").is_string(), "git_unmanaged", "지원하는 앱 프로젝트 Git 저장소가 아닙니다.");
    const auto projectId = project.at("projectId").get<std::string>();
    require(project::isObjectId(projectId) && (!result.linked || projectId == result.projectId), "git_project_mismatch", "작업 공간과 공유 Git 저장소의 프로젝트가 다릅니다.");
    result.projectId = projectId; return result;
}

storage::StoreResult<RepositoryLayout> GitRepository::layout() const
{
    try { return readLayout(); } catch (const std::exception& value) { return detail::error(value); }
}

storage::StoredProject GitRepository::committedProject(const std::string& commit, const std::function<bool()>& cancelled) const
{
    using namespace detail;
    require(oid(commit), "git_oid", "정확한 커밋 식별자가 필요합니다.");
    const auto info = readLayout();
    require(trim(checked(command({ "cat-file", "-t", commit }, root_, info.adminDirectory, {}, cancelled))) == "commit", "git_commit", "커밋 객체만 프로젝트 후보로 열 수 있습니다.");
    const auto text = checked(command({ "show", commit + ":project.json" }, root_, info.adminDirectory, {}, cancelled, false, 64 * 1024 * 1024));
    auto parsed = project::readProjectJson(text);
    require(std::holds_alternative<project::Project>(parsed), "git_project", "대상 커밋의 프로젝트 문서가 유효하지 않습니다.");
    auto model = std::get<project::Project>(std::move(parsed)); require(model.id == info.projectId, "git_project_mismatch", "다른 프로젝트의 커밋은 작업 공간으로 열 수 없습니다.");
    return { std::move(model), hash(text), false };
}

}
