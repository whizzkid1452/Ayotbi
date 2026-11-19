#include "GitInternal.h"
#include "storage/FileIO.h"
#include <nlohmann/json.hpp>
#include <picosha2.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <limits>
#include <random>
#include <sstream>

namespace ayotbi::version {
namespace detail {
namespace fs = std::filesystem;
using Json = nlohmann::json;
std::string utf8(const fs::path& path) { const auto text = path.u8string(); return { text.begin(), text.end() }; }
fs::path path(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }
std::string hash(const std::string& text) { return picosha2::hash256_hex_string(text.begin(), text.end()); }
std::string trim(std::string text)
{
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
    return text;
}
bool oid(const std::string& value) { return value.size() == 40 && value.find_first_not_of("0123456789abcdef") == std::string::npos; }
void require(bool condition, const char* code, const std::string& message) { if (!condition) throw Failure(code, message); }
std::string checked(const process::CommandResult& result, bool* preserve)
{
    if (result.started && !result.stopped) { if (preserve) *preserve = true; throw Failure("git_termination", "Git 도구를 종료하지 못했습니다. 작업 후보를 보존했습니다."); }
    require(!result.cancelled, "cancelled", "Git 작업을 취소했습니다.");
    require(!result.timedOut, "git_timeout", "Git 도구의 제한 시간을 초과했습니다.");
    require(!result.outputLimited && !result.controlFailed, "git_control", "Git 출력 제한 또는 상태 조회 오류로 작업을 중단했습니다.");
    require(result.started, "git_start", "Git 도구 실행 실패: " + result.startError);
    require(result.succeeded(), "git_failed", "Git 작업 실패: " + trim(result.error.empty() ? result.output : result.error));
    return result.output;
}
storage::StoreError error(const std::exception& value)
{
    const auto* failure = dynamic_cast<const Failure*>(&value);
    return { failure ? failure->code : "git_io", value.what(), {} };
}
process::Environment environment(const GitTools& tools)
{
    auto result = process::currentEnvironment(); std::string originalPath;
    for (auto iterator = result.begin(); iterator != result.end();) {
        auto key = iterator->first;
        std::transform(key.begin(), key.end(), key.begin(), [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
        if (key == "PATH") { originalPath = iterator->second; iterator = result.erase(iterator); }
        else if (key.starts_with("GIT_")) iterator = result.erase(iterator);
        else ++iterator;
    }
#ifdef _WIN32
    constexpr char separator = ';'; constexpr auto emptyConfig = "NUL";
#else
    constexpr char separator = ':'; constexpr auto emptyConfig = "/dev/null";
#endif
    result["PATH"] = utf8(tools.lfs.parent_path()) + separator + utf8(tools.git.parent_path()) + separator + originalPath;
    result["GIT_CONFIG_NOSYSTEM"] = "1"; result["GIT_CONFIG_GLOBAL"] = emptyConfig;
    result["GIT_TERMINAL_PROMPT"] = "0"; result["GIT_PAGER"] = "cat"; result["GIT_OPTIONAL_LOCKS"] = "0";
    result["LC_ALL"] = "C"; return result;
}
fs::path findExecutable(const std::vector<fs::path>& folders, const char* name)
{
    for (const auto& folder : folders) if (!folder.empty() && fs::is_regular_file(folder / name)) return fs::absolute(folder / name);
    return {};
}
void checkTools(const GitTools& tools)
{
    require(tools.git.is_absolute() && fs::is_regular_file(tools.git), "git_missing", "Git 실행 파일을 찾지 못했습니다.");
    require(tools.lfs.is_absolute() && fs::is_regular_file(tools.lfs), "lfs_missing", "Git LFS 실행 파일을 찾지 못했습니다.");
}
std::string canonical(const project::Project& model)
{
    auto result = project::writeProjectJson(model);
    require(std::holds_alternative<std::string>(result), "invalid_project", "유효한 프로젝트만 버전으로 기록할 수 있습니다.");
    return std::get<std::string>(std::move(result));
}
fs::path temporary(const fs::path& parent, const std::string& prefix)
{
    storage::detail::ensureDirectory(parent); std::random_device random; constexpr char hex[] = "0123456789abcdef";
    std::string suffix; for (int i = 0; i < 32; ++i) suffix += hex[random() & 15];
    const auto folder = parent / (prefix + suffix);
    require(fs::create_directory(folder), "git_stage_exists", "Git 작업 후보 폴더가 이미 존재합니다."); return folder;
}
Cleanup::~Cleanup() { if (!preserve) { std::error_code ignored; fs::remove_all(folder, ignored); } }
std::optional<std::string> fingerprint(const fs::path& file)
{
    storage::detail::rejectSymlink(file);
    return fs::exists(file) ? std::optional(hash(storage::detail::readText(file))) : std::nullopt;
}
void copyContent(const fs::path& source, const fs::path& destination, const std::string& expectedHash, const std::function<bool()>& cancelled)
{
    storage::detail::requireRegularFile(source); storage::detail::ensureDirectory(destination.parent_path());
    storage::detail::StagedFile output(destination.parent_path()); std::ifstream input(source, std::ios::binary);
    require(static_cast<bool>(input), "content_read", "음원·플러그인 상태를 읽지 못했습니다.");
    std::array<char, 65536> block; picosha2::hash256_one_by_one digest;
    while (input) {
        require(!cancelled || !cancelled(), "cancelled", "스냅샷 복사를 취소했습니다.");
        input.read(block.data(), static_cast<std::streamsize>(block.size())); const auto count = static_cast<std::size_t>(input.gcount());
        digest.process(block.begin(), block.begin() + static_cast<std::ptrdiff_t>(count)); output.append({ block.data(), count });
    }
    require(input.eof(), "content_read", "음원·플러그인 상태를 끝까지 읽지 못했습니다."); digest.finish();
    require(picosha2::get_hash_hex_string(digest) == expectedHash, "content_changed", "복사 중 음원·플러그인 상태 해시가 달라졌습니다.");
    output.finish(); storage::detail::replaceFile(output.path(), destination);
}
std::vector<std::string> split(const std::string& text, char separator)
{
    std::vector<std::string> result; std::size_t start = 0;
    while (start < text.size()) {
        const auto end = text.find(separator, start); result.push_back(text.substr(start, end == std::string::npos ? end : end - start));
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return result;
}
}
using namespace detail;

GitTools discoverTools()
{
    std::vector<fs::path> folders; const auto env = process::currentEnvironment();
#ifdef _WIN32
    constexpr char separator = ';'; constexpr auto gitName = "git.exe"; constexpr auto lfsName = "git-lfs.exe";
#else
    constexpr char separator = ':'; constexpr auto gitName = "git"; constexpr auto lfsName = "git-lfs";
#endif
    for (const auto& [key, value] : env) {
        auto upper = key; std::transform(upper.begin(), upper.end(), upper.begin(), [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
        if (upper == "PATH") for (const auto& folder : split(value, separator)) if (path(folder).is_absolute()) folders.push_back(path(folder));
    }
#ifdef _WIN32
    for (const auto& [key, value] : env) {
        auto upper = key; std::transform(upper.begin(), upper.end(), upper.begin(), [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
        if (upper == "PROGRAMFILES" || upper == "PROGRAMFILES(X86)") {
            folders.push_back(path(value) / "Git/cmd"); folders.push_back(path(value) / "Git/mingw64/bin"); folders.push_back(path(value) / "Git LFS");
        }
    }
#else
    for (const auto* folder : { "/usr/bin", "/opt/homebrew/bin", "/usr/local/bin" }) folders.emplace_back(folder);
#endif
    return { findExecutable(folders, gitName), findExecutable(folders, lfsName) };
}

GitRepository::GitRepository(fs::path root, GitTools tools) : root_(fs::weakly_canonical(fs::absolute(root))), tools_(std::move(tools)) {}

process::CommandResult GitRepository::command(const std::vector<std::string>& arguments, const fs::path& worktree,
    const fs::path& repository, const std::optional<fs::path>& index, const std::function<bool()>& cancelled, bool installLfsHooks, std::size_t outputLimitBytes, const std::optional<fs::path>& inputFile) const
{
    checkTools(tools_); process::Command request;
    request.workingDirectory = worktree; request.environment = environment(tools_); request.cancelled = cancelled; request.outputLimitBytes = outputLimitBytes;
    request.inputFile = inputFile; request.environment["GIT_NO_REPLACE_OBJECTS"] = "1";
    auto gitDirectory = repository;
    if (repository == root_ / ".git" && fs::exists(repository)) gitDirectory = readLayout().adminDirectory;
    if (index) request.environment["GIT_INDEX_FILE"] = utf8(*index);
    request.arguments = { utf8(tools_.git), "--no-pager", "-c", "core.longpaths=true",
        "-c", "core.fsmonitor=false", "-c", "core.autocrlf=false", "-c", "core.quotepath=false",
        "-c", "commit.gpgsign=false", "-c", "i18n.commitEncoding=UTF-8", "-c", "i18n.logOutputEncoding=UTF-8",
        "-c", "filter.lfs.required=true", "-c", "filter.lfs.process=git-lfs filter-process", "-c", "filter.lfs.clean=git-lfs clean -- %f",
        "-c", "filter.lfs.smudge=git-lfs smudge -- %f", "-c", "core.hooksPath=" + utf8(installLfsHooks ? repository / "hooks" : root_ / ".local/git/no-hooks"),
        "--git-dir=" + utf8(gitDirectory), "--work-tree=" + utf8(worktree), "-C", utf8(worktree) };
    request.arguments.insert(request.arguments.end(), arguments.begin(), arguments.end()); return process::run(request);
}

storage::StoreResult<std::set<std::string>> GitRepository::trackedAudio() const
{
    try {
        const auto repository = root_ / ".git";
        storage::detail::rejectSymlink(repository);
        if (!fs::exists(repository)) return std::set<std::string> {};

        (void)requireManaged();
        std::set<std::string> hashes;
        const auto paths = checked(command({ "ls-files", "-z", "--", "assets/" }, root_, repository));
        for (const auto& path : split(paths, '\0')) {
            if (!path.starts_with("assets/") || !path.ends_with(".wav") || path.size() != 75) continue;

            auto hash = path.substr(7, 64);
            if (hash.find_first_not_of("0123456789abcdef") == std::string::npos)
                hashes.insert(std::move(hash));
        }

        return hashes;
    } catch (const std::exception& value) { return error(value); }
}

project::Id GitRepository::requireManaged() const
{
    const auto info = readLayout();
    auto parsed = project::readProjectJson(storage::detail::readText(root_ / "project.json"));
    require(std::holds_alternative<project::Project>(parsed) && std::get<project::Project>(parsed).id == info.projectId,
        "git_project_mismatch", "Git 저장소와 프로젝트 식별자가 다릅니다.");
    return info.projectId;
}

RepositoryStatus GitRepository::inspect() const
{
    checkTools(tools_); RepositoryStatus result;
    process::Command version; version.workingDirectory = root_; version.environment = environment(tools_);
    version.arguments = { utf8(tools_.git), "--version" }; result.gitVersion = trim(checked(process::run(version)));
    version.arguments = { utf8(tools_.lfs), "version" }; result.lfsVersion = trim(checked(process::run(version)));
    require(result.gitVersion.starts_with("git version ") && result.lfsVersion.starts_with("git-lfs/"), "git_tools", "Git·LFS 도구의 버전 응답이 유효하지 않습니다.");
    storage::detail::rejectSymlink(root_ / ".git");
    if (!fs::exists(root_ / ".git")) return result;
    const auto projectId = requireManaged(); result.initialised = true;
    auto saved = project::readProjectJson(storage::detail::readText(root_ / "project.json"));
    result.savedSourceHash = hash(canonical(std::get<project::Project>(saved)));
    const auto reference = trim(checked(command({ "symbolic-ref", "--quiet", "HEAD" }, root_, root_ / ".git")));
    require(reference.starts_with("refs/heads/"), "git_detached", "브랜치를 선택한 상태에서 버전을 기록해주세요."); result.branch = reference.substr(11);
    const auto head = command({ "show-ref", "--verify", "--quiet", reference }, root_, root_ / ".git");
    if (head.started && head.stopped && head.exitCode == 1 && !head.timedOut && !head.cancelled && !head.outputLimited && !head.controlFailed) return result;
    (void) checked(head);
    result.head = trim(checked(command({ "rev-parse", "--verify", reference + "^{commit}" }, root_, root_ / ".git")));
    require(oid(*result.head), "git_oid", "지원하지 않는 Git 객체 식별자입니다.");
    const auto json = checked(command({ "show", *result.head + ":project.json" }, root_, root_ / ".git", {}, {}, false, 64 * 1024 * 1024));
    auto parsed = project::readProjectJson(json); require(std::holds_alternative<project::Project>(parsed), "git_project", "현재 커밋의 프로젝트 문서가 유효하지 않습니다.");
    require(std::get<project::Project>(parsed).id == projectId, "git_project_mismatch", "현재 커밋이 다른 프로젝트의 문서를 가리킵니다.");
    result.committedSourceHash = hash(canonical(std::get<project::Project>(parsed))); return result;
}

storage::StoreResult<RepositoryStatus> GitRepository::status() const
{
    try { return inspect(); } catch (const std::exception& value) { return error(value); }
}

storage::StoreResult<RepositoryStatus> GitRepository::initialise()
{
    try {
        checkTools(tools_); storage::ProjectStore store(root_); const auto saved = stored(store.load());
        storage::detail::FileLock lock(root_ / ".local/write.lock");
        require(hash(storage::detail::readText(root_ / "project.json")) == saved.documentHash, "stale_document", "초기화 중 프로젝트 저장본이 변경되었습니다.");
        storage::detail::rejectSymlink(root_ / ".git");
        if (fs::exists(root_ / ".git")) return inspect();
        for (const auto& [name, text] : { std::pair { ".gitattributes", attributes }, std::pair { ".gitignore", ignores } }) {
            storage::detail::rejectSymlink(root_ / name);
            require(!fs::exists(root_ / name) || storage::detail::readText(root_ / name, 65536) == text,
                "git_metadata_exists", "기존 .gitattributes·.gitignore를 보존했습니다. 앱 프로젝트용 파일과 다릅니다.");
        }
        const auto stage = temporary(root_ / ".local/git", "init-"); Cleanup cleanup { stage };
        const auto repository = stage / "repository.git", empty = stage / "empty-template"; storage::detail::ensureDirectory(empty);
        checked(command({ "init", "--initial-branch=main", "--object-format=sha1", "--template=" + utf8(empty) }, root_, repository), &cleanup.preserve);
        checked(command({ "lfs", "install", "--local" }, root_, repository, {}, {}, true), &cleanup.preserve);
        const auto unset = command({ "config", "--local", "--unset-all", "core.worktree" }, root_, repository);
        if (unset.exitCode != 5) checked(unset, &cleanup.preserve);
        storage::detail::atomicWrite(stage, repository / "ayotbi-project.json", Json { { "version", 1 }, { "objectFormat", "sha1" }, { "projectId", saved.project.id } }.dump(2));
        for (const auto& [name, text] : { std::pair { ".gitattributes", attributes }, std::pair { ".gitignore", ignores } })
            if (!fs::exists(root_ / name)) storage::detail::atomicWrite(stage, root_ / name, text);
        require(!fs::exists(root_ / ".git"), "git_exists", "초기화 중 다른 Git 저장소가 생성되어 기존 저장소를 유지했습니다.");
        fs::rename(repository, root_ / ".git"); storage::detail::syncDirectory(root_);
        return inspect();
    } catch (const std::exception& value) { return error(value); }
}

void detail::validateCommitText(const Author& author, const std::string& message)
{
    const auto invalidIdentity = [](const std::string& text) { return text.empty() || text.size() > 256 || text.find_first_of("\r\n<>") != std::string::npos || text.find('\0') != std::string::npos; };
    require(!invalidIdentity(author.name) && !invalidIdentity(author.email), "git_author", "작성자 이름·이메일을 한 줄로 입력해주세요.");
    require(!message.empty() && message.size() <= 16384 && message.find('\0') == std::string::npos, "git_message", "커밋 메시지는 비어 있지 않은 16KiB 이하의 글이어야 합니다.");
    try { (void) Json { author.name, author.email, message }.dump(); }
    catch (const Json::exception&) { throw Failure("git_text", "작성자와 커밋 메시지는 올바른 UTF-8이어야 합니다."); }
}

GitRepository::CommitObject GitRepository::writeCommitObject(const project::Project& model, const storage::ProjectStore& store,
    const fs::path& stage, const fs::path& repository, const Author& author, const std::string& message, const std::vector<std::string>& parents,
    const std::function<bool()>& cancelled, const std::function<void(CommitStage)>& observer, bool* preserve) const
{
    std::map<std::string, std::pair<fs::path, std::string>> contents;
    for (const auto& [digest, asset] : model.assets) { (void) asset; contents.emplace("assets/" + digest + ".wav", std::pair { store.contentPath(storage::ContentKind::audio, digest), digest }); }
    for (const auto& [id, plugin] : model.plugins) {
        (void) id; require(plugin.stateHash.has_value(), "plugin_snapshot_required", "플러그인 전체 상태를 수집해 저장한 뒤 커밋해주세요.");
        const auto& digest = *plugin.stateHash; contents.emplace("plugin-states/" + digest + ".bin", std::pair { store.contentPath(storage::ContentKind::pluginState, digest), digest });
    }
    std::uintmax_t bytes = 0;
    for (const auto& [name, content] : contents) {
        (void) name; storage::detail::requireRegularFile(content.first); const auto size = fs::file_size(content.first);
        require(size <= std::numeric_limits<std::uintmax_t>::max() - bytes, "git_disk_space", "미디어 크기 합계를 표현할 수 없습니다."); bytes += size;
    }
    require(bytes < std::numeric_limits<std::uintmax_t>::max() / 2 && fs::space(root_).available > bytes * 2 + 256ULL * 1024 * 1024,
        "git_disk_space", "일관된 후보와 LFS 객체를 만들 디스크 여유가 부족합니다.");
    const auto worktree = stage / "snapshot", index = stage / "index"; storage::detail::ensureDirectory(worktree);
    const auto source = canonical(model);
    storage::detail::atomicWrite(stage, worktree / "project.json", source);
    storage::detail::atomicWrite(stage, worktree / ".gitattributes", attributes); storage::detail::atomicWrite(stage, worktree / ".gitignore", ignores);
    for (const auto& [name, content] : contents) copyContent(content.first, worktree / name, content.second, cancelled);
    const auto run = [&](const std::vector<std::string>& arguments) { return checked(command(arguments, worktree, repository, index, cancelled), preserve); };
    (void) run({ "read-tree", "--empty" }); (void) run({ "add", "--force", "--all", "--", "." });
    const auto tree = trim(run({ "write-tree" })); require(oid(tree), "git_tree", "Git 트리 식별자가 유효하지 않습니다.");
    std::set<std::string> expected { ".gitattributes", ".gitignore", "project.json" };
    for (const auto& [name, content] : contents) {
        expected.insert(name); const auto pointer = run({ "cat-file", "blob", tree + ":" + name });
        const auto size = fs::file_size(worktree / name);
        require((size == 0 && pointer.empty()) || pointer == "version https://git-lfs.github.com/spec/v1\noid sha256:" + content.second + "\nsize " + std::to_string(size) + "\n",
            "lfs_pointer", "음원·플러그인 상태가 올바른 LFS 포인터로 기록되지 않았습니다.");
    }
    const auto paths = split(run({ "ls-tree", "-r", "--name-only", "-z", tree }), '\0');
    require(std::set<std::string>(paths.begin(), paths.end()) == expected
        && trim(run({ "rev-parse", tree + ":project.json" })) == trim(run({ "hash-object", "--no-filters", "--", utf8(worktree / "project.json") })),
        "git_snapshot", "Git 트리에 요청한 스냅샷 이외의 파일이 포함되었습니다.");
    if (observer) observer(CommitStage::prepared);
    std::vector<std::string> commit { "-c", "user.name=" + author.name, "-c", "user.email=" + author.email, "commit-tree", tree };
    for (const auto& parent : parents) {
        require(oid(parent), "git_oid", "커밋 부모의 전체 식별자가 필요합니다.");
        commit.push_back("-p"); commit.push_back(parent);
    }
    commit.push_back("-m"); commit.push_back(message); const auto object = trim(run(commit)); require(oid(object), "git_commit", "Git 커밋 식별자가 유효하지 않습니다.");
    if (observer) observer(CommitStage::objectWritten);
    (void) run({ "-c", "lfs.fetchexclude=", "lfs", "fsck", "--objects", "--dry-run", object });
    return { object, hash(source), index };
}

storage::StoreResult<CommitResult> GitRepository::commitSaved(const CommitRequest& request, const std::function<bool()>& cancelled,
    const std::function<void(CommitStage)>& observer)
{
    std::optional<CommitResult> published;
    try {
        validateCommitText(request.author, request.message);
        require(!cancelled || !cancelled(), "cancelled", "Git 커밋을 취소했습니다.");
        storage::ProjectStore store(root_); const auto saved = stored(store.load());
        storage::detail::FileLock lock(root_ / ".local/write.lock");
        require(saved.documentHash == request.expectedDocumentHash && hash(storage::detail::readText(root_ / "project.json")) == request.expectedDocumentHash,
            "stale_document", "요청한 저장본과 현재 프로젝트 파일이 다릅니다. 다시 저장 상태를 확인해주세요.");
        const auto current = inspect();
        require(current.initialised && current.branch == request.branch && current.head == request.expectedHead, "stale_head", "브랜치·이전 커밋이 변경되었습니다. 이력을 새로 확인해주세요.");
        require(storage::detail::readText(root_ / ".gitattributes", 65536) == attributes && storage::detail::readText(root_ / ".gitignore", 65536) == ignores,
            "git_metadata_changed", "프로젝트의 Git·LFS 규칙이 변경되어 원본을 보존했습니다.");
        const auto repository = readLayout().adminDirectory;
        const auto originalIndex = fingerprint(repository / "index");
        const auto indexState = command(current.head ? std::vector<std::string> { "diff-index", "--cached", "--quiet", *current.head, "--" }
            : std::vector<std::string> { "ls-files", "--stage", "-z" }, root_, repository);
        bool indexClean = false;
        if (current.head && indexState.exitCode == 1 && indexState.started && indexState.stopped && !indexState.timedOut
            && !indexState.cancelled && !indexState.outputLimited && !indexState.controlFailed) indexClean = false;
        else { const auto output = checked(indexState); indexClean = current.head.has_value() || output.empty(); }
        const auto stage = temporary(root_ / ".local/git", "commit-");
        Cleanup cleanup { stage };
        const auto observe = [&](CommitStage state) {
            if (observer) observer(state);
            if (state == CommitStage::prepared)
                require(hash(storage::detail::readText(root_ / "project.json")) == request.expectedDocumentHash,
                    "stale_document", "커밋 준비 중 저장 파일이 바뀌었습니다.");
        };
        const auto object = writeCommitObject(saved.project, store, stage, repository, request.author, request.message,
            current.head ? std::vector<std::string> { *current.head } : std::vector<std::string> {}, cancelled, observe, &cleanup.preserve);
        require(hash(storage::detail::readText(root_ / "project.json")) == request.expectedDocumentHash,
            "stale_document", "공개 전 저장 파일이 바뀌었습니다.");
        const auto branch = "refs/heads/" + current.branch;
        const auto update = command({ "update-ref", "-m", "Ayotbi saved snapshot", branch, object.commit, current.head.value_or(std::string(40, '0')) }, stage / "snapshot", repository, object.index, cancelled);
        if (!update.succeeded() && update.started && update.stopped && !update.timedOut && !update.cancelled && !update.controlFailed && !update.outputLimited)
            throw Failure("stale_head", "다른 작업이 브랜치를 먼저 갱신하여 후보 커밋을 공개하지 않았습니다.");
        checked(update, &cleanup.preserve); published = CommitResult { object.commit, current.branch, object.sourceHash, false, {} };
        if (observer) observer(CommitStage::refUpdated);
        if (!indexClean || fingerprint(repository / "index") != originalIndex) published->notice = "커밋은 기록됐습니다. 별도로 임시 저장한 Git 색인은 변경하지 않았습니다.";
        else {
            const auto indexLock = repository / "index.lock"; std::error_code linkError;
            fs::create_hard_link(object.index, indexLock, linkError);
            if (linkError) published->notice = "커밋은 기록됐습니다. Git 색인 잠금·파일시스템을 확인해주세요. 기존 색인은 보존했습니다.";
            else {
                struct IndexLock { fs::path file; ~IndexLock() { std::error_code ignored; fs::remove(file, ignored); } } owned { indexLock };
                if (fingerprint(repository / "index") == originalIndex) {
                    storage::detail::replaceFile(indexLock, repository / "index"); published->indexSynchronized = true;
                    if (observer) observer(CommitStage::indexPublished);
                } else published->notice = "커밋은 기록됐습니다. 동시에 변경된 Git 색인은 보존했습니다.";
            }
        }
        return *published;
    } catch (const std::exception& value) {
        if (published) { published->notice = "커밋은 기록됐습니다. 후속 색인 상태를 확인해주세요: " + std::string(value.what()); return *published; }
        return error(value);
    }
}

storage::StoreResult<std::optional<Author>> GitRepository::configuredAuthor() const
{
    try {
        checkTools(tools_);
        const auto read = [&](const char* key, bool global) -> std::string {
            if (!global) {
                const auto result = command({ "config", "--local", "--get", key }, root_, root_ / ".git");
                return result.succeeded() ? trim(result.output) : std::string {};
            }
            // Project commands ignore the global file for reproducibility; identity is the one value read from it.
            process::Command request;
            request.workingDirectory = root_;
            request.environment = environment(tools_);
            request.environment.erase("GIT_CONFIG_GLOBAL");
            request.arguments = { utf8(tools_.git), "config", "--global", "--get", key };
            const auto result = process::run(request);
            return result.succeeded() ? trim(result.output) : std::string {};
        };
        Author author { read("user.name", false), read("user.email", false) };
        if (author.name.empty()) author.name = read("user.name", true);
        if (author.email.empty()) author.email = read("user.email", true);
        if (author.name.empty() || author.email.empty()) return std::optional<Author> {};
        validateCommitText(author, "identity");
        return std::optional<Author> { std::move(author) };
    } catch (const std::exception& value) { return error(value); }
}

storage::StoreResult<std::monostate> GitRepository::setAuthor(const Author& author) const
{
    try {
        validateCommitText(author, "identity");
        require(fs::exists(root_ / ".git"), "git_not_initialised", "먼저 프로젝트 버전 저장소를 초기화해주세요.");
        checked(command({ "config", "--local", "user.name", author.name }, root_, root_ / ".git"));
        checked(command({ "config", "--local", "user.email", author.email }, root_, root_ / ".git"));
        return std::monostate {};
    } catch (const std::exception& value) { return error(value); }
}

storage::StoreResult<std::vector<HistoryEntry>> GitRepository::history(int limit) const
{
    try {
        require(limit >= 1 && limit <= 100, "history_limit", "이력은 한 번에 1~100개까지 조회합니다.");
        const auto current = inspect(); require(current.initialised, "git_not_initialised", "먼저 프로젝트 버전 저장소를 초기화해주세요.");
        std::vector<HistoryEntry> result; if (!current.head) return result;
        const auto revisions = split(trim(checked(command({ "rev-list", "--max-count=" + std::to_string(limit), *current.head }, root_, root_ / ".git"))), '\n');
        for (const auto& revision : revisions) {
            require(oid(revision), "git_history", "이력의 객체 식별자가 유효하지 않습니다.");
            const auto fields = split(checked(command({ "show", "--no-patch", "--format=%H%x00%P%x00%an%x00%ae%x00%at%x00%B%x00", revision }, root_, root_ / ".git")), '\0');
            require(fields.size() == 7 && fields[0] == revision, "git_history", "이력의 메타데이터 형식이 유효하지 않습니다.");
            result.push_back({ revision, trim(fields[5]), fields[4], { fields[2], fields[3] }, split(fields[1], ' ') });
        }
        return result;
    } catch (const std::exception& value) { return error(value); }
}

storage::StoreResult<GraphPage> GitRepository::graphHistory(int limit, std::size_t offset,
    const std::string& reference, const std::vector<GraphReference>& expected) const
{
    try {
        require(limit >= 1 && limit <= 100, "history_limit", "그래프는 한 번에 1~100개까지 조회합니다.");
        require(offset == 0 || !expected.empty(), "git_graph_changed", "그래프를 먼저 새로고침해주세요.");
        const auto layout = readLayout();
        const auto readReferences = [&] {
            std::vector<GraphReference> references;
            const auto raw = checked(command({ "for-each-ref", "--sort=refname", "--format=%(objectname) %(refname)",
                "refs/heads/", "refs/remotes/" }, root_, layout.adminDirectory));
            for (const auto& line : split(trim(raw), '\n')) {
                const auto space = line.find(' ');
                require(space != std::string::npos && oid(line.substr(0, space)), "git_graph",
                    "Git 그래프의 참조 형식이 유효하지 않습니다.");
                references.push_back({ line.substr(space + 1), line.substr(0, space) });
            }
            return references;
        };
        GraphPage page;
        page.references = readReferences();
        require(expected.empty() || expected == page.references, "git_graph_changed",
            "브랜치 이력이 바뀌었습니다. 그래프를 새로고침해주세요.");

        std::vector<std::string> args { "log", "--topo-order", "--decorate=short", "--skip=" + std::to_string(offset),
            "--max-count=" + std::to_string(limit + 1), "-z", "--format=%H%x00%P%x00%D%x00%an%x00%s%x00%ae%x00%at%x00%b" };
        const auto firstTip = args.size();
        for (const auto& tip : page.references)
            if (reference.empty() || tip.name == reference) args.push_back(tip.commit);

        if (args.size() == firstTip) {
            require(reference.empty(), "git_graph_changed", "브랜치가 없어졌습니다. 그래프를 새로고침해주세요.");
            return page;
        }

        args.emplace_back("--");
        const auto raw = checked(command(args, root_, layout.adminDirectory));
        require(page.references == readReferences(), "git_graph_changed",
            "조회 중 브랜치 이력이 바뀌었습니다. 그래프를 새로고침해주세요.");
        const auto fields = split(raw, '\0');
        constexpr std::size_t width = 8;
        require(fields.size() % width == 0, "git_graph", "Git 그래프의 커밋 메타데이터가 유효하지 않습니다.");

        const auto rowCount = std::min(fields.size() / width, static_cast<std::size_t>(limit));
        page.entries.reserve(rowCount);
        for (std::size_t index = 0; index < rowCount * width; index += width) {
            const auto parents = split(fields[index + 1], ' ');
            require(oid(fields[index]) && std::all_of(parents.begin(), parents.end(), oid),
                "git_graph", "Git 그래프의 커밋 식별자가 유효하지 않습니다.");
            page.entries.push_back({ fields[index], fields[index + 4], fields[index + 3], fields[index + 2], parents,
                fields[index + 5], fields[index + 6], trim(fields[index + 7]) });
        }

        page.hasMore = fields.size() / width > rowCount;
        return page;
    } catch (const std::exception& failure) { return detail::error(failure); }
}

}
