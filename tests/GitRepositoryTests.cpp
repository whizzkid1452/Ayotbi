#include "version/GitRepository.h"
#include "storage/FileIO.h"
#include <nlohmann/json.hpp>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using namespace ayotbi;
int checks = 0;
void require(bool value, const std::string& message) { ++checks; if (!value) throw std::runtime_error(message); }
template <typename T> T success(storage::StoreResult<T> value)
{
    if (const auto* error = std::get_if<storage::StoreError>(&value)) throw std::runtime_error(error->code + ": " + error->message);
    ++checks; return std::get<T>(std::move(value));
}
template <typename T> void failure(const storage::StoreResult<T>& value, const char* code)
{
    const auto* error = std::get_if<storage::StoreError>(&value);
    require(error && error->code == code, std::string("Expected ") + code + (error ? ", got " + error->code + ": " + error->message : ", got success"));
}
std::string utf8(const fs::path& path) { const auto bytes = path.u8string(); return { bytes.begin(), bytes.end() }; }
void write(const fs::path& file, const std::string& text)
{
    fs::create_directories(file.parent_path()); std::ofstream output(file, std::ios::binary); output.write(text.data(), static_cast<std::streamsize>(text.size()));
    require(static_cast<bool>(output), "Fixture write failed");
}
std::string git(const version::GitTools& tools, const fs::path& root, const std::vector<std::string>& arguments)
{
    process::Command request; request.workingDirectory = root; request.environment = process::currentEnvironment();
    for (auto iterator = request.environment.begin(); iterator != request.environment.end();) {
        if (iterator->first.starts_with("GIT_")) iterator = request.environment.erase(iterator); else ++iterator;
    }
#ifdef _WIN32
    request.environment["GIT_CONFIG_GLOBAL"] = "NUL";
#else
    request.environment["GIT_CONFIG_GLOBAL"] = "/dev/null";
#endif
    request.environment["GIT_CONFIG_NOSYSTEM"] = "1";
    request.arguments = { utf8(tools.git), "-c", "core.hooksPath=" + utf8(root / ".local/no-hooks"), "--git-dir=" + utf8(root / ".git"), "--work-tree=" + utf8(root) };
    request.arguments.insert(request.arguments.end(), arguments.begin(), arguments.end()); const auto result = process::run(request);
    require(result.succeeded(), "Fixture git failed: " + result.error); auto output = result.output;
    while (!output.empty() && (output.back() == '\n' || output.back() == '\r')) output.pop_back(); return output;
}
std::string wave()
{
    std::string output;
    const auto little = [&](std::uint32_t value, int bytes) { for (int i = 0; i < bytes; ++i) output.push_back(static_cast<char>((value >> (i * 8)) & 255)); };
    output += "RIFF"; little(100, 4); output += "WAVEfmt "; little(16, 4); little(1, 2); little(1, 2); little(48000, 4); little(96000, 4); little(2, 2); little(16, 2);
    output += "data"; little(64, 4); for (int i = 0; i < 32; ++i) little(1000, 2); return output;
}
void run()
{
    const auto tools = version::discoverTools(); require(!tools.git.empty() && !tools.lfs.empty(), "Real Git and Git LFS required");
    const auto temporary = fs::temp_directory_path() / ("ayotbi-git-" + std::to_string(std::random_device {}())); fs::create_directory(temporary);
    const auto root = fs::canonical(temporary);
    struct Cleanup { fs::path folder; ~Cleanup() { std::error_code error; fs::remove_all(folder, error); } } cleanup { root };
    (void) git(tools, root, { "init", "--initial-branch=main" });
    const auto song = root / fs::path(u8"한글 프로젝트 공백"); storage::ProjectStore store(song);
    const auto audioFile = root / "audio.wav"; write(audioFile, wave());
    const auto audioHash = success(store.importContent(storage::ContentKind::audio, audioFile));
    const auto stateHash = success(store.importPluginState(std::span<const char>("opaque-state", 12)));
    project::Project model; model.id = "git-song"; model.name = "같은 시점";
    model.tracks.emplace("track", project::Track { "트랙" }); model.trackOrder = { "track" }; model.routes.emplace("output", project::Route { "track" });
    model.assets.emplace(audioHash, project::AudioAsset { 48000, 1, { 32 } }); model.audioClips.emplace("clip", project::AudioClip { "track", audioHash, {}, {}, { 32 } });
    model.plugins.emplace("plugin", project::Plugin { project::PluginFormat::vst3, "test-plugin", stateHash }); model.tracks.at("track").pluginChain = { "plugin" };
    const auto save = [&](const project::Project& project, const std::optional<std::string>& expected) {
        return success(store.save({ std::make_shared<const project::Project>(project), "git-generation", 0 }, expected)).documentHash;
    };
    auto document = save(model, {}); write(song / ".local/private.txt", "excluded recovery fixture"); write(song / "unrelated.txt", "unrelated source");
    version::GitRepository repository(song, tools);
    require(!success(repository.status()).initialised && !fs::exists(song / ".git"), "Parent repo was mistaken for project repo");
    auto status = success(repository.initialise()); require(status.initialised && status.branch == "main" && !status.head, "Initial repository state differs");
    require(!fs::exists(root / ".git/index") && !fs::exists(root / ".git/refs/heads/main"), "Project setup modified parent Git state");
    require(git(tools, song, { "config", "--local", "--get", "filter.lfs.required" }) == "true", "LFS filters not local");
    require(fs::is_regular_file(song / ".git/hooks/pre-push") && !fs::exists(song / ".local/git/no-hooks/pre-push"), "Official LFS pre-push hook installed in wrong location");
    require(success(repository.initialise()).branch == "main", "Initialisation retry not idempotent");
    version::CommitRequest request { document, "main", "첫 번째 저장 버전", {}, { "검증 사용자", "test@example.invalid" } };
    const auto first = success(repository.commitSaved(request)); require(first.indexSynchronized && first.notice.empty(), "Initial index did not synchronize");
    status = success(repository.status()); require(status.head == first.commit && status.committedSourceHash == first.sourceHash, "Published head/source identity differs");
    const auto files = git(tools, song, { "ls-tree", "-r", "--name-only", first.commit });
    require(files.find(".local") == std::string::npos && files.find("unrelated.txt") == std::string::npos && files.find("plugin-states/" + stateHash + ".bin") != std::string::npos,
        "Non-snapshot files leaked or plugin state omitted");
    require(git(tools, song, { "show", first.commit + ":assets/" + audioHash + ".wav" }).find("oid sha256:" + audioHash) != std::string::npos, "Audio not stored as LFS pointer");
    require(git(tools, song, { "show", first.commit + ":plugin-states/" + stateHash + ".bin" }).find("oid sha256:" + stateHash) != std::string::npos, "Plugin state not stored as LFS pointer");
    require(success(store.load()).documentHash == document && !git(tools, song, { "status", "--porcelain", "--untracked-files=no" }).size(), "Commit changed saved source or left tracked changes");
    require(success(repository.trackedAudio()) == std::set { audioHash }, "Git index did not report its tracked WAV");
    auto history = success(repository.history()); require(history.size() == 1 && history[0].commit == first.commit && history[0].author.name == request.author.name
        && history[0].message == request.message && history[0].parents.empty(), "Initial history differs");
    request.expectedHead = first.commit; request.expectedDocumentHash = "stale";
    failure(repository.commitSaved(request), "stale_document"); require(success(repository.status()).head == first.commit, "Stale save moved branch"); request.expectedDocumentHash = document;
    request.expectedHead.reset(); failure(repository.commitSaved(request), "stale_head"); request.expectedHead = first.commit;
    model.name = "두 번째 저장 버전"; document = save(model, document); request.expectedDocumentHash = document; request.message = "두 번째 커밋\n\n여러 줄 본문";
    const auto second = success(repository.commitSaved(request)); require(second.indexSynchronized, "Second index did not synchronize");
    history = success(repository.history()); require(history.size() == 2 && history.front().parents == std::vector<std::string> { first.commit }
        && history.front().message == request.message, "History parent/message lost");
    (void) git(tools, song, { "update-ref", "refs/heads/earlier", first.commit });
    const auto firstPage = success(repository.graphHistory(1));
    require(firstPage.hasMore && firstPage.entries.size() == 1 && firstPage.entries.front().commit == second.commit,
        "First graph page did not start at the latest commit");
    require(firstPage.entries.front().email == request.author.email && !firstPage.entries.front().timestamp.empty()
        && firstPage.entries.front().subject + (firstPage.entries.front().body.empty() ? "" : "\n\n" + firstPage.entries.front().body) == request.message,
        "Graph entry lost the author email, time or message body");
    const auto olderPage = success(repository.graphHistory(1, 1, {}, firstPage.references));
    require(!olderPage.hasMore && olderPage.entries.size() == 1 && olderPage.entries.front().commit == first.commit,
        "Second graph page duplicated or skipped history");
    const auto filtered = success(repository.graphHistory(1, 0, "refs/heads/earlier"));
    require(!filtered.hasMore && filtered.entries.size() == 1 && filtered.entries.front().commit == first.commit,
        "Branch filter included a commit unreachable from the selected reference");
    (void) git(tools, song, { "update-ref", "refs/heads/earlier", second.commit, first.commit });
    failure(repository.graphHistory(1, 1, {}, firstPage.references), "git_graph_changed");

    // An unrelated native Git staging area is retained byte for byte.
    (void) git(tools, song, { "add", "--", "unrelated.txt" }); const auto indexBytes = storage::detail::readText(song / ".git/index");
    model.masterGainDb = -3; document = save(model, document); request.expectedDocumentHash = document; request.expectedHead = second.commit; request.message = "색인을 섞지 않는 커밋";
    const auto third = success(repository.commitSaved(request)); require(!third.indexSynchronized && !third.notice.empty(), "External staging not reported");
    require(storage::detail::readText(song / ".git/index") == indexBytes
        && git(tools, song, { "ls-tree", "-r", "--name-only", third.commit }).find("unrelated.txt") == std::string::npos, "External staging changed/leaked");
    (void) git(tools, song, { "read-tree", third.commit });
    request.expectedHead = third.commit;
    const auto raced = repository.commitSaved(request, {}, [&](version::CommitStage stage) {
        if (stage == version::CommitStage::objectWritten) (void) git(tools, song, { "update-ref", "refs/heads/main", second.commit, third.commit });
    });
    failure(raced, "stale_head"); require(success(repository.status()).head == second.commit, "CAS failure overwrote competing branch");
    (void) git(tools, song, { "update-ref", "refs/heads/main", third.commit, second.commit });
    const auto beforeCancel = storage::detail::readText(song / "project.json"); failure(repository.commitSaved(request, [] { return true; }), "cancelled");
    require(storage::detail::readText(song / "project.json") == beforeCancel && success(repository.status()).head == third.commit, "Cancel changed source/head");
    const auto object = song / ".git/lfs/objects" / stateHash.substr(0, 2) / stateHash.substr(2, 2) / stateHash;
    const auto broken = repository.commitSaved(request, {}, [&](version::CommitStage stage) { if (stage == version::CommitStage::objectWritten) fs::remove(object); });
    require(std::holds_alternative<storage::StoreError>(broken) && success(repository.status()).head == third.commit && !fs::exists(object), "Missing LFS object published or source changed");
    require(storage::detail::readText(store.contentPath(storage::ContentKind::pluginState, stateHash)) == "opaque-state", "Failed LFS validation damaged source state");
    const auto repaired = success(repository.commitSaved(request)); require(repaired.indexSynchronized && fs::is_regular_file(object), "LFS cache did not refill from immutable source");
    request.expectedHead = repaired.commit;
    const auto preserved = success(repository.commitSaved(request, {}, [&](version::CommitStage stage) {
        if (stage == version::CommitStage::refUpdated) write(song / ".git/index.lock", "external lock fixture");
    }));
    require(!preserved.indexSynchronized && !preserved.notice.empty() && success(repository.status()).head == preserved.commit
        && storage::detail::readText(song / ".git/index.lock") == "external lock fixture", "Post-publish index failure misreported or unknown lock removed");
    fs::remove(song / ".git/index.lock"); (void) git(tools, song, { "read-tree", preserved.commit });
    failure(repository.history(0), "history_limit");
    auto missing = tools; missing.lfs = song / "missing-lfs"; failure(version::GitRepository(song, missing).status(), "lfs_missing");
    auto badText = request; badText.author.name = std::string("invalid\xff", 8); failure(repository.commitSaved(badText), "git_text");
    const auto metadata = root / "metadata-conflict"; fs::create_directory(metadata); storage::ProjectStore other(metadata);
    auto otherModel = model; otherModel.id = "other"; otherModel.assets.clear(); otherModel.audioClips.clear(); otherModel.plugins.clear(); otherModel.tracks.at("track").pluginChain.clear();
    success(other.save({ std::make_shared<const project::Project>(otherModel), "other-generation", 0 }, {})); write(metadata / ".gitignore", "user-owned\n");
    failure(version::GitRepository(metadata, tools).initialise(), "git_metadata_exists");
    require(storage::detail::readText(metadata / ".gitignore") == "user-owned\n" && !fs::exists(metadata / ".git"), "Initialisation overwrote existing metadata");
    fs::remove(metadata / ".gitignore"); (void) git(tools, metadata, { "init", "--initial-branch=main" });
    failure(version::GitRepository(metadata, tools).initialise(), "git_unmanaged");
    require(!fs::exists(metadata / ".git/ayotbi-project.json"), "Unmanaged repository was silently adopted");
    const auto emptyState = success(store.importPluginState({}));
    model.plugins.emplace("empty-state", project::Plugin { project::PluginFormat::vst3, "stateless-plugin", emptyState }); model.tracks.at("track").pluginChain.push_back("empty-state");
    document = save(model, document); request.expectedDocumentHash = document; request.expectedHead = preserved.commit; request.message = "빈 상태도 유효한 버전";
    const auto empty = success(repository.commitSaved(request));
    require(git(tools, song, { "show", empty.commit + ":plugin-states/" + emptyState + ".bin" }).empty(), "Canonical empty LFS file rejected/rewritten");
    require(git(tools, song, { "config", "--local", "--list" }).find("core.worktree=") == std::string::npos, "Temporary worktree path leaked into repository config");
    const auto moved = root / fs::path(u8"이동한 프로젝트"); fs::rename(song, moved);
    require(success(version::GitRepository(moved, tools).status()).head == empty.commit && success(storage::ProjectStore(moved).load()).project == model,
        "Relocated project lost Git/media/model state");
}
}
int main()
{
    try { run(); std::cout << checks << " real Git/LFS checks passed\n"; return 0; }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
