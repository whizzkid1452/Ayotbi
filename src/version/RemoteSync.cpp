#include "RemoteSync.h"

#include "GitInternal.h"
#include "storage/FileIO.h"

#include <nlohmann/json.hpp>
#include <sstream>
#include <regex>
#include <set>

namespace ayotbi::version {
namespace {

using namespace detail;
using Json = nlohmann::json;
constexpr int transferTimeoutMs = 20 * 60 * 1000;
constexpr auto documentLimit = 64 * 1024 * 1024;

void validateLink(const RemoteLink& link)
{
    static const std::regex projectId(R"(^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$)");
    const bool github = !link.githubRepository.empty();
    const bool valid = github ? link.origin == "https://github.com" && validGitHubRepository(link.githubRepository)
        : validRemoteOrigin(link.origin) && std::regex_match(link.projectId, projectId);
    require(valid, "remote_settings",
        "HTTPS 협업 서버 주소와 프로젝트 식별자를 확인해주세요.");
    validateBranchText(link.branch);
}

std::string remoteUrl(const RemoteLink& link)
{
    if (!link.githubRepository.empty()) return link.origin + "/" + link.githubRepository + ".git";

    return link.origin + "/git/" + link.projectId + ".git";
}

void notifyStage(const RemoteTransferOptions& options, RemoteStage stage)
{
    require(!options.cancelled || !options.cancelled(), "cancelled", "전송을 취소했습니다.");
    if (options.onStage)
        options.onStage(stage);
}

void writeLink(const RepositoryLayout& layout, const RemoteLink& link)
{
    const auto staging = layout.primaryRoot / ".local/staging";
    storage::detail::ensureDirectory(staging);
    Json data { { "version", 1 }, { "origin", link.origin }, { "projectId", link.projectId }, { "branch", link.branch } };
    if (!link.githubRepository.empty()) data["githubRepository"] = link.githubRepository;

    storage::detail::atomicWrite(staging, layout.commonDirectory / "ayotbi-remote.json", data.dump(2));
}

std::string encodeBasicAuth(std::string_view input)
{
    constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string encoded;
    for (std::size_t offset = 0; offset < input.size(); offset += 3) {
        const auto remaining = input.size() - offset;
        const auto first = static_cast<unsigned char>(input[offset]);
        const auto second = remaining > 1 ? static_cast<unsigned char>(input[offset + 1]) : 0;
        const auto third = remaining > 2 ? static_cast<unsigned char>(input[offset + 2]) : 0;
        encoded += alphabet[first >> 2];
        encoded += alphabet[((first & 3) << 4) | (second >> 4)];
        encoded += remaining > 1 ? alphabet[((second & 15) << 2) | (third >> 6)] : '=';
        encoded += remaining > 2 ? alphabet[third & 63] : '=';
    }

    return encoded;
}

std::string remoteCommand(const GitTools& tools, const fs::path& folder, const std::optional<RepositoryLayout>& layout,
    const RemoteAccess& access, const RemoteTransferOptions& options, const std::vector<std::string>& args,
    bool network, std::size_t limit = 4 * 1024 * 1024)
{
    checkTools(tools);
    const auto url = remoteUrl(access.link);
    process::Command request;
    request.workingDirectory = folder;
    request.environment = environment(tools);
    request.environment.erase("AYOTBI_REMOTE_TOKEN");
    request.environment["GIT_NO_REPLACE_OBJECTS"] = "1";
    request.environment["GIT_LFS_SKIP_SMUDGE"] = "1";
    request.environment["GCM_INTERACTIVE"] = "never";
    request.cancelled = options.cancelled;
    request.timeoutMs = network ? transferTimeoutMs : 60000;
    request.outputLimitBytes = limit;
    request.arguments = { utf8(tools.git), "--no-pager", "-c", "core.longpaths=true",
        "-c", "core.fsmonitor=false", "-c", "core.hooksPath=" + utf8(folder / ".local/git/no-hooks"),
        "-c", "protocol.allow=never", "-c", "protocol.https.allow=always",
        "-c", "http.followRedirects=false", "-c", "http.sslVerify=true", "-c", "credential.helper=",
        "-c", "remote.ayotbi.url=" + url, "-c", "lfs.url=" + url + "/info/lfs",
        "-c", "lfs.pushurl=" + url + "/info/lfs", "-c", "lfs.basictransfersonly=true", "-c", "lfs.allowincompletepush=false" };
    if (access.link.origin.starts_with("http://"))
        request.arguments.insert(request.arguments.end(), { "-c", "protocol.http.allow=always" });
    if (layout) {
        request.arguments.push_back("--git-dir=" + utf8(layout->adminDirectory));
        request.arguments.push_back("--work-tree=" + utf8(folder));
        request.arguments.insert(request.arguments.end(), { "-c", "lfs.storage=" + utf8(layout->commonDirectory / "lfs") });
    }
    if (network) {
        static const std::regex tokenPattern(R"(^[A-Za-z0-9_-]{43}$)");
        static const std::regex githubToken(R"(^[A-Za-z0-9_]{20,255}$)");
        const bool github = !access.link.githubRepository.empty();
        require(std::regex_match(access.token, github ? githubToken : tokenPattern),
            "remote_auth", "연결에 사용할 계정에 로그인한 뒤 다시 시도해주세요.");
        request.environment["GIT_CONFIG_COUNT"] = "1";
        request.environment["GIT_CONFIG_KEY_0"] = "http." + url + ".extraHeader";
        if (github) {
            const auto userAndToken = "x-access-token:" + access.token;
            request.environment["GIT_CONFIG_VALUE_0"] = "Authorization: Basic " + encodeBasicAuth(userAndToken);
        } else {
            request.environment["GIT_CONFIG_VALUE_0"] = "Authorization: Bearer " + access.token;
        }
    }

    request.arguments.insert(request.arguments.end(), args.begin(), args.end());
    const auto result = process::run(request);
    require(!result.cancelled, "cancelled", "원격 전송을 취소했습니다.");
    require(!result.timedOut, "remote_timeout", "원격 전송 시간이 초과되었습니다. 연결을 확인하고 다시 시도해주세요.");
    require(!result.started || result.stopped, "remote_stop", "Git 도구의 종료를 확인할 수 없습니다. 후보 폴더를 보존합니다.");
    if (!result.succeeded()) {
        const auto detail = result.error + "\n" + result.output;
        const auto has = [&](std::string_view text) { return detail.find(text) != std::string::npos; };
        if (has("Authentication failed") || has("returned error: 401") || has("returned error: 403") || has("Authorization error"))
            throw Failure("remote_auth", "세션 만료 또는 프로젝트 전송 권한 부족입니다.");
        if (has("required_lfs_object_missing"))
            throw Failure("remote_media", "서버에 필요한 LFS 객체가 없습니다. 음원과 플러그인 상태를 확인해주세요.");
        if (has("shared_branch_protected"))
            throw Failure("remote_protected", "공유 브랜치입니다. 작업 브랜치로 전송해주세요.");
        if (has("non-fast-forward") || has("fetch first") || has("failed to update ref"))
            throw Failure("remote_stale", "원격 브랜치가 바뀌었습니다. 먼저 가져오세요.");
        if (has("remote rejected") || has("pre-receive hook declined"))
            throw Failure("remote_rejected", "서버가 커밋 검증을 거절했습니다.");
        throw Failure(network ? "remote_transfer" : "remote_git", network
            ? "전송에 실패했습니다. 연결·저장 공간·프로젝트 권한을 확인해주세요."
            : "받은 Git 버전의 구조를 확인할 수 없습니다.");
    }

    return result.output;
}

void checkBranch(const GitTools& tools, const fs::path& folder, const RemoteAccess& access,
    const RemoteTransferOptions& options)
{
    (void) remoteCommand(tools, folder, {}, access, options, { "check-ref-format", "refs/heads/" + access.link.branch }, false);
}

std::string readCommit(const GitTools& tools, const fs::path& folder, const RepositoryLayout& layout, const RemoteAccess& access,
    const RemoteTransferOptions& options, const std::string& ref)
{
    const auto commit = trim(remoteCommand(tools, folder, layout, access, options, { "rev-parse", "--verify", ref + "^{commit}" }, false));
    require(oid(commit), "remote_commit", "Git 커밋 식별자가 유효하지 않습니다.");
    return commit;
}

project::Project readDocument(const std::string& text)
{
    auto result = project::readProjectJson(text);
    require(std::holds_alternative<project::Project>(result), "remote_document", "받은 프로젝트 문서가 유효하지 않습니다.");
    return std::get<project::Project>(std::move(result));
}

void materialise(const fs::path& folder, const RepositoryLayout& layout, const std::string& document, const project::Project& model,
    const std::string& commit, const GitTools& tools, const RemoteAccess& access, const RemoteTransferOptions& options)
{
    const auto read = [&](std::vector<std::string> args, std::size_t limit) {
        return remoteCommand(tools, folder, layout, access, options, args, false, limit);
    };
    std::map<std::string, std::string> media;
    for (const auto& [digest, asset] : model.assets) {
        (void) asset;
        media.emplace("assets/" + digest + ".wav", digest);
    }
    for (const auto& [id, plugin] : model.plugins) {
        (void) id;
        require(plugin.stateHash.has_value(), "remote_plugin_state", "플러그인 전체 상태가 없는 버전입니다.");
        media.emplace("plugin-states/" + *plugin.stateHash + ".bin", *plugin.stateHash);
    }

    std::set<std::string> paths { "project.json", ".gitattributes", ".gitignore" };
    for (const auto& [name, digest] : media) {
        (void) digest;
        paths.insert(name);
    }
    const auto tree = split(read({ "ls-tree", "-r", "-z", commit }, 4 * 1024 * 1024), '\0');
    for (const auto& entry : tree) {
        const auto tab = entry.find('\t');
        require(tab != std::string::npos && entry.starts_with("100644 blob ") && paths.erase(entry.substr(tab + 1)) == 1,
            "remote_tree", "받은 버전에 지원하지 않는 파일이 있습니다.");
    }
    require(paths.empty() && read({ "cat-file", "blob", commit + ":.gitattributes" }, 1024) == attributes &&
        read({ "cat-file", "blob", commit + ":.gitignore" }, 1024) == ignores,
        "remote_tree", "받은 버전의 Git 파일 규칙이 다릅니다.");

    const auto stage = folder / ".local/staging";
    storage::detail::ensureDirectory(stage);
    for (const auto& [name, digest] : media) {
        const auto pointer = read({ "cat-file", "blob", commit + ":" + name }, 256);
        const auto target = folder / name;
        if (pointer.empty() && name.starts_with("plugin-states/") && digest == hash("")) {
            storage::detail::ensureDirectory(target.parent_path());
            storage::detail::atomicWrite(stage, target, "");
            continue;
        }

        const auto source = layout.commonDirectory / "lfs/objects" / digest.substr(0, 2) / digest.substr(2, 2) / digest;
        storage::detail::requireRegularFile(source);
        require(pointer == "version https://git-lfs.github.com/spec/v1\noid sha256:" + digest + "\nsize " +
            std::to_string(fs::file_size(source)) + "\n", "remote_pointer", "받은 미디어 포인터가 객체 크기·해시와 다릅니다.");
        copyContent(source, target, digest, options.cancelled);
    }

    (void) read({ "read-tree", commit }, 1024);
    storage::detail::atomicWrite(stage, folder / ".gitattributes", attributes);
    storage::detail::atomicWrite(stage, folder / ".gitignore", ignores);
    storage::detail::atomicWrite(stage, layout.commonDirectory / "ayotbi-project.json",
        Json{ { "version", 1 }, { "objectFormat", "sha1" }, { "projectId", model.id } }.dump(2));
    writeLink(layout, access.link);
    storage::detail::atomicWrite(stage, folder / "project.json", document);
    (void) stored(storage::ProjectStore(folder).load());
}

}

bool validGitHubRepository(const std::string& text)
{
    static const std::regex pattern(R"(^[A-Za-z0-9][A-Za-z0-9-]{0,38}/[A-Za-z0-9_.-]{1,100}$)");
    const auto slash = text.find('/');
    if (slash == std::string::npos || !std::regex_match(text, pattern)) return false;

    const auto name = text.substr(slash + 1);
    return name != "." && name != ".." && !name.ends_with(".git");
}

bool validRemoteOrigin(const std::string& text)
{
    static const std::regex pattern(R"(^(https|http)://([A-Za-z0-9]+(?:[.-][A-Za-z0-9]+)*)(?::([1-9][0-9]{0,4}))?$)");
    std::smatch match;
    if (text.size() > 253 || !std::regex_match(text, match, pattern) || (match[1] == "http" && match[2] != "127.0.0.1"))
        return false;

    return !match[3].matched || std::stoi(match[3]) <= 65535;
}

storage::StoreResult<std::optional<RemoteLink>> readRemoteLink(const fs::path& folder)
{
    try {
        const auto layout = stored(GitRepository(folder).layout());
        const auto file = layout.commonDirectory / "ayotbi-remote.json";
        storage::detail::rejectSymlink(file);
        if (!fs::exists(file)) return std::optional<RemoteLink>();

        const auto json = Json::parse(storage::detail::readText(file, 4096));
        require(json.at("version") == 1 && json.size() == (json.contains("githubRepository") ? 5 : 4),
            "remote_settings", "원격 연결 형식을 확인해주세요.");
        RemoteLink link { json.at("origin").get<std::string>(), json.at("projectId").get<std::string>(),
            json.at("branch").get<std::string>(), json.value("githubRepository", std::string {}) };
        validateLink(link);
        return std::optional(std::move(link));
    } catch (const std::exception& failure) { return detail::error(failure); }
}

storage::StoreResult<std::monostate> saveRemoteLink(const fs::path& folder, const RemoteLink& link)
{
    try {
        validateLink(link);
        const auto layout = stored(GitRepository(folder).layout());
        const auto lockFolder = layout.primaryRoot / ".local/git";
        storage::detail::ensureDirectory(lockFolder);
        storage::detail::FileLock lock(lockFolder / "remote.lock");
        checkBranch(discoverTools(), folder, { link, {} }, {});
        writeLink(layout, link);
        return std::monostate();
    } catch (const std::exception& failure) { return detail::error(failure); }
}

storage::StoreResult<RemoteVersion> pushRemote(const fs::path& folder, const RemoteAccess& access, const RemoteTransferOptions& options)
{
    try {
        validateLink(access.link);
        const auto tools = discoverTools();
        checkBranch(tools, folder, access, options);
        GitRepository repository(folder, tools);
        const auto layout = stored(repository.layout());
        const auto commit = readCommit(tools, folder, layout, access, options, "HEAD");

        notifyStage(options, RemoteStage::media);
        (void) remoteCommand(tools, folder, layout, access, options, { "lfs", "push", "ayotbi", commit }, true);
        notifyStage(options, RemoteStage::git);
        (void) remoteCommand(tools, folder, layout, access, options,
            { "push", "--porcelain", "--no-verify", "ayotbi", commit + ":refs/heads/" + access.link.branch }, true);
        // Record what the server now has so ahead/behind counts are right without another fetch.
        (void) remoteCommand(tools, folder, layout, access, options, { "update-ref", trackingReference(access.link), commit }, false);
        return RemoteVersion { commit, {}, std::pair { 0, 0 } };
    } catch (const std::exception& failure) { return detail::error(failure); }
}

std::string trackingReference(const RemoteLink& link)
{
    const auto remoteId = link.githubRepository.empty() ? link.projectId : hash(link.githubRepository);
    return "refs/remotes/ayotbi/" + hash(link.origin) + "/" + remoteId + "/" + link.branch;
}

storage::StoreResult<std::optional<std::pair<int, int>>> trackingCounts(const fs::path& folder, const RemoteLink& link)
{
    try {
        validateLink(link);
        const auto tools = discoverTools();
        const auto layout = stored(GitRepository(folder, tools).layout());
        process::Command request;
        request.workingDirectory = folder;
        request.environment = environment(tools);
        const auto git = [&](std::vector<std::string> arguments) {
            request.arguments = { utf8(tools.git), "--no-pager", "--git-dir=" + utf8(layout.adminDirectory), "-C", utf8(folder) };
            request.arguments.insert(request.arguments.end(), arguments.begin(), arguments.end());
            return process::run(request);
        };
        const auto ref = trackingReference(link);
        const auto remote = git({ "rev-parse", "--verify", "--quiet", ref + "^{commit}" });
        if (!remote.succeeded()) return std::optional<std::pair<int, int>> {};
        const auto head = git({ "rev-parse", "--verify", "--quiet", "HEAD^{commit}" });
        if (!head.succeeded()) return std::optional<std::pair<int, int>> {};
        const auto counts = git({ "rev-list", "--left-right", "--count", "HEAD..." + ref });
        require(counts.succeeded(), "git_counts", "원격과 현재 브랜치의 커밋 차이를 계산하지 못했습니다.");
        std::istringstream stream(counts.output);
        int outgoing = 0, incoming = 0;
        require(static_cast<bool>(stream >> outgoing >> incoming), "git_counts", "커밋 차이 응답이 유효하지 않습니다.");
        return std::optional<std::pair<int, int>> { std::pair { incoming, outgoing } };
    } catch (const std::exception& failure) { return detail::error(failure); }
}

storage::StoreResult<RemoteVersion> fetchRemote(const fs::path& folder, const RemoteAccess& access, const RemoteTransferOptions& options)
{
    try {
        validateLink(access.link);
        const auto tools = discoverTools();
        checkBranch(tools, folder, access, options);
        const auto layout = stored(GitRepository(folder, tools).layout());
        const auto ref = trackingReference(access.link);

        notifyStage(options, RemoteStage::git);
        (void) remoteCommand(tools, folder, layout, access, options,
            { "fetch", "--no-write-fetch-head", "--no-tags", "--no-recurse-submodules", "ayotbi", "refs/heads/" + access.link.branch + ":" + ref }, true);
        const auto commit = readCommit(tools, folder, layout, access, options, ref);
        RemoteVersion fetched { commit, {}, {} };
        const auto status = stored(GitRepository(folder, tools).status());
        if (status.head) {
            const auto range = *status.head + "..." + commit;
            const auto counts = remoteCommand(tools, folder, layout, access, options, { "rev-list", "--left-right", "--count", range }, false);
            std::istringstream countStream(counts);
            int outgoing = 0, incoming = 0;
            if (countStream >> outgoing >> incoming) fetched.incomingOutgoing = std::pair { incoming, outgoing };
        }

        return fetched;
    } catch (const std::exception& failure) { return detail::error(failure); }
}

storage::StoreResult<RemoteVersion> fetchRemoteForPull(const fs::path& folder, const RemoteAccess& access, const RemoteTransferOptions& options)
{
    try {
        auto fetched = stored(fetchRemote(folder, access, options));
        if (fetched.incomingOutgoing && fetched.incomingOutgoing->first > 0) {
            const auto tools = discoverTools();
            const auto layout = stored(GitRepository(folder, tools).layout());
            notifyStage(options, RemoteStage::media);
            (void) remoteCommand(tools, folder, layout, access, options, { "lfs", "fetch", "ayotbi", fetched.commit }, true);
        }
        return fetched;
    } catch (const std::exception& failure) { return detail::error(failure); }
}

storage::StoreResult<RemoteVersion> pullRemote(const fs::path& destination, const RemoteAccess& access, const RemoteTransferOptions& options)
{
    try {
        validateLink(access.link);
        const auto tools = discoverTools();
        const auto folder = fs::absolute(destination).lexically_normal();
        require(fs::is_directory(folder.parent_path()) && !folder.filename().empty(), "remote_destination", "받을 상위 폴더가 필요합니다.");
        checkBranch(tools, folder.parent_path(), access, options);
        notifyStage(options, RemoteStage::git);
        require(fs::create_directory(folder), "remote_destination", "같은 이름의 기존 폴더를 보존했습니다.");
        Cleanup cleanup { folder };
        try {
            (void) remoteCommand(tools, folder.parent_path(), {}, access, options, { "clone", "--no-checkout", "--single-branch", "--no-tags",
                "--template=", "--branch", access.link.branch, remoteUrl(access.link), utf8(folder) }, true);
            const RepositoryLayout layout { folder, folder / ".git", folder / ".git", {}, false };
            const auto commit = readCommit(tools, folder, layout, access, options, "HEAD");
            const auto raw = remoteCommand(tools, folder, layout, access, options, { "cat-file", "blob", commit + ":project.json" }, false, documentLimit);
            const auto model = readDocument(raw);
            notifyStage(options, RemoteStage::media);
            (void) remoteCommand(tools, folder, layout, access, options, { "lfs", "fetch", "ayotbi", commit }, true);
            notifyStage(options, RemoteStage::verification);
            materialise(folder, layout, raw, model, commit, tools, access, options);

            cleanup.preserve = true;
            return RemoteVersion { commit, folder, {} };
        } catch (const Failure& failure) {
            cleanup.preserve = failure.code == "remote_stop";
            throw;
        }
    } catch (const std::exception& failure) { return detail::error(failure); }
}

}
