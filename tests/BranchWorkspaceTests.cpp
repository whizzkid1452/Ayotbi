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
std::string save(storage::ProjectStore& store, const project::Project& model, const std::optional<std::string>& expected)
{ return success(store.save({ std::make_shared<const project::Project>(model), "branch-test-generation", 0 }, expected)).documentHash; }
version::CommitResult commit(version::GitRepository& repository, const storage::StoredProject& saved, const char* message)
{
    const auto status = success(repository.status());
    return success(repository.commitSaved({ saved.documentHash, status.branch, message, status.head, { "브랜치 검증", "test@example.invalid" } }));
}
std::string wave()
{
    std::string bytes;
    const auto little = [&](std::uint32_t value, int count) { for (int index = 0; index < count; ++index) bytes.push_back(static_cast<char>((value >> (index * 8)) & 255)); };
    bytes += "RIFF"; little(100, 4); bytes += "WAVEfmt "; little(16, 4); little(1, 2); little(1, 2); little(48000, 4); little(96000, 4); little(2, 2); little(16, 2);
    bytes += "data"; little(64, 4); for (int index = 0; index < 32; ++index) little(1000, 2); return bytes;
}
void run()
{
    const auto temporary = fs::temp_directory_path() / ("ayotbi-branches-" + std::to_string(std::random_device {}())); fs::create_directory(temporary);
    const auto root = fs::canonical(temporary);
    struct Cleanup { fs::path folder; ~Cleanup() { std::error_code error; fs::remove_all(folder, error); } } cleanup { root };
    storage::ProjectStore store(root); project::Project model; model.id = "branches-song"; model.name = "원본";
    model.tracks.emplace("track", project::Track { "오디오" }); model.trackOrder = { "track" }; model.routes.emplace("output", project::Route { "track" });
    const auto waveFile = root / "source.wav"; { std::ofstream output(waveFile, std::ios::binary); const auto bytes = wave(); output.write(bytes.data(), static_cast<std::streamsize>(bytes.size())); }
    const auto audio = success(store.importContent(storage::ContentKind::audio, waveFile));
    model.assets.emplace(audio, project::AudioAsset { 48000, 1, { 32 } }); model.audioClips.emplace("clip", project::AudioClip { "track", audio, {}, {}, { 32 } });
    const auto state = success(store.importPluginState(std::span<const char>("opaque", 6)));
    const auto emptyState = success(store.importPluginState({}));
    model.plugins.emplace("plugin", project::Plugin { project::PluginFormat::vst3, "known-plugin", state });
    model.plugins.emplace("stateless", project::Plugin { project::PluginFormat::vst3, "stateless", emptyState });
    model.tracks.at("track").pluginChain = { "plugin", "stateless" };
    auto document = save(store, model, {}); version::GitRepository repository(root);
    success(repository.initialise()); const auto initial = commit(repository, success(store.load()), "초기 버전");
    const auto originalIndex = storage::detail::readText(root / ".git/index");
    const auto feature = success(repository.createBranch({ "variation/한글", "main", initial.commit }));
    require(feature.head == initial.commit, "Branch starts from wrong commit");
    failure(repository.createBranch({ "variation/한글", "main", initial.commit }), "git_branch_exists");
    require(std::holds_alternative<storage::StoreError>(repository.createBranch({ "../invalid", "main", initial.commit })), "Invalid branch name accepted");
    failure(repository.createBranch({ "stale", "main", std::string(40, '0') }), "stale_head");
    auto candidate = success(repository.prepareWorkspace(feature.name, feature.head));
    require(candidate.created && candidate.folder != root && candidate.stored.project == model, "New workspace lost model or reused source folder");
    require(storage::detail::readText(root / ".git/index") == originalIndex && success(store.load()).documentHash == document, "Candidate changed source index/document");
    version::GitRepository featureRepository(candidate.folder); storage::ProjectStore featureStore(candidate.folder);
    const auto layout = success(featureRepository.layout());
    require(layout.linked && layout.commonDirectory == root / ".git" && layout.primaryRoot == root && layout.projectId == model.id, "Linked workspace layout wrong");
    require(success(featureStore.load()).project.plugins.at("stateless").stateHash == emptyState
        && fs::file_size(featureStore.contentPath(storage::ContentKind::pluginState, emptyState)) == 0, "Empty state hydration failed");
    model.masterGainDb = -3; document = save(store, model, document);
    const auto mainDraft = success(repository.prepareWorkspace("main", initial.commit));
    require(mainDraft.folder == root && mainDraft.stored.project.masterGainDb == -3 && !mainDraft.created, "Main uncommitted draft overwritten by Git snapshot");
    auto featureModel = candidate.stored.project; featureModel.tracks.at("track").gainDb = -6;
    auto featureDocument = save(featureStore, featureModel, candidate.stored.documentHash);
    const auto second = commit(featureRepository, success(featureStore.load()), "분기의 변경");
    require(success(repository.status()).head == initial.commit && success(featureRepository.status()).head == second.commit, "Linked commit moved source branch");
    failure(repository.activateWorkspace(candidate), "stale_document");
    candidate = success(repository.prepareWorkspace(feature.name, second.commit));
    auto forged = candidate; forged.stored.project.masterGainDb = -12; failure(repository.activateWorkspace(forged), "git_workspace_model");
    success(repository.activateWorkspace(candidate)); require(success(repository.activeWorkspace()) == candidate.folder, "Active workspace bookmark lost");
    require(success(featureRepository.activeWorkspace()) == candidate.folder, "Explicit linked folder redirected to another workspace");
    const auto list = success(repository.branches()); require(list.size() == 2, "Branch list wrong");
    for (const auto& branch : list) require(branch.workspace && branch.managedWorkspace, "Owned worktree not recognised");
    require(success(repository.status()).savedSourceHash != success(repository.status()).committedSourceHash, "Uncommitted saved source not distinguished from Git");
    success(repository.activateWorkspace(mainDraft)); require(success(repository.activeWorkspace()) == root, "Main workspace bookmark failed");
    featureModel.name = "보존할 분기 초안"; featureDocument = save(featureStore, featureModel, featureDocument);
    failure(repository.activateWorkspace(candidate), "stale_document"); require(success(repository.activeWorkspace()) == root, "Stale candidate changed active workspace");
    candidate = success(repository.prepareWorkspace(feature.name, second.commit)); require(candidate.stored.project.name == featureModel.name, "Existing branch draft reset to HEAD");
    success(repository.activateWorkspace(candidate));
    const auto bookmarkFile = root / ".local/active-workspace.json"; const auto bookmark = storage::detail::readText(bookmarkFile);
    auto malicious = nlohmann::json::parse(bookmark); malicious["workspace"] = "../../outside";
    storage::detail::atomicWrite(root / ".local/staging", bookmarkFile, malicious.dump());
    failure(repository.activeWorkspace(), "git_workspace_scope"); storage::detail::atomicWrite(root / ".local/staging", bookmarkFile, bookmark);
    success(repository.createBranch({ "resume", "main", initial.commit }));
    const auto interrupted = repository.prepareWorkspace("resume", initial.commit, {}, [](version::WorkspaceStage stage) {
        if (stage == version::WorkspaceStage::registered) throw std::runtime_error("simulated shutdown after registration");
    });
    require(std::holds_alternative<storage::StoreError>(interrupted), "Registration failure accepted");
    const auto resumed = success(repository.prepareWorkspace("resume", initial.commit)); require(resumed.stored.project.masterGainDb == 0, "Preparing workspace did not resume from bound commit");
    success(repository.createBranch({ "after-data", "main", initial.commit }));
    const auto afterData = repository.prepareWorkspace("after-data", initial.commit, {}, [](version::WorkspaceStage stage) {
        if (stage == version::WorkspaceStage::contentReady) throw std::runtime_error("simulated shutdown after data");
    });
    require(std::holds_alternative<storage::StoreError>(afterData), "Data phase failure accepted");
    const auto ready = success(repository.prepareWorkspace("after-data", initial.commit)); require(ready.stored.project.masterGainDb == 0, "Materialized workspace could not resume");
    success(repository.createBranch({ "race", "main", initial.commit })); auto race = success(repository.prepareWorkspace("race", initial.commit));
    version::GitRepository raceRepository(race.folder); const auto moved = commit(raceRepository, race.stored, "활성화 전 새 커밋");
    require(moved.commit != initial.commit, "Race fixture did not advance branch"); failure(repository.activateWorkspace(race), "stale_head");
    require(success(repository.activeWorkspace()) == candidate.folder, "Ref race changed activation bookmark");
    const auto before = success(store.load());
    failure(repository.prepareWorkspace("main", initial.commit, [] { return true; }), "cancelled");
    require(success(store.load()).documentHash == before.documentHash && storage::detail::readText(root / ".git/index") == originalIndex, "Failed/cancelled prepare touched source");
    // Large musical JSON must not inherit the small diagnostic-output limit.
    std::cout << "Branch preservation, resume and stale-candidate cases passed; large JSON start\n" << std::flush;
    project::Pattern pattern; pattern.length = { 960 };
    for (int index = 0; index < 45000; ++index) pattern.notes.emplace("n-" + std::to_string(index), project::Note { { index % 96 * 10 }, { 10 }, 60 + index % 12, 100 });
    featureModel.patterns.emplace("large-pattern", std::move(pattern));
    const auto encoded = std::get<std::string>(project::writeProjectJson(featureModel)); require(encoded.size() > 4 * 1024 * 1024, "Large JSON test is too small");
    std::cout << "Large JSON bytes: " << encoded.size() << '\n' << std::flush;
    featureDocument = save(featureStore, featureModel, featureDocument); std::cout << "Large document saved\n" << std::flush;
    const auto large = commit(featureRepository, success(featureStore.load()), "큰 음악 문서"); std::cout << "Large commit published\n" << std::flush;
    success(featureRepository.createBranch({ "large", feature.name, large.commit }));
    const auto largeWorkspace = success(featureRepository.prepareWorkspace("large", large.commit));
    require(largeWorkspace.stored.project.patterns.at("large-pattern").notes.size() == 45000 && success(version::GitRepository(largeWorkspace.folder).status()).head == large.commit,
        "Large committed JSON was truncated or lost");
}
}
int main()
{
    try { run(); std::cout << checks << " branch/workspace checks passed\n"; return 0; }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
