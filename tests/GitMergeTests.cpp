#include "version/GitRepository.h"
#include "storage/FileIO.h"

#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>

namespace {
using namespace ayotbi;
namespace fs = std::filesystem;
int checks = 0;

void require(bool value, const std::string& message)
{
    ++checks;
    if (!value) throw std::runtime_error(message);
}

template<class T> T success(storage::StoreResult<T> value)
{
    if (const auto* error = std::get_if<storage::StoreError>(&value))
        throw std::runtime_error(error->code + ": " + error->message);
    ++checks;
    return std::get<T>(std::move(value));
}

template<class T> void failure(const storage::StoreResult<T>& value, const char* expected)
{
    const auto* error = std::get_if<storage::StoreError>(&value);
    require(error && error->code == expected, std::string("Expected ") + expected + (error ? ", got " + error->code + ": " + error->message : ", got success"));
}

std::string addWave(storage::ProjectStore& store, const fs::path& file, int sample)
{
    std::string bytes;
    const auto little = [&](std::uint32_t value, int count) {
        for (int index = 0; index < count; ++index) bytes.push_back(static_cast<char>((value >> (index * 8)) & 255));
    };
    bytes += "RIFF"; little(100, 4); bytes += "WAVEfmt "; little(16, 4); little(1, 2); little(1, 2);
    little(48000, 4); little(96000, 4); little(2, 2); little(16, 2);
    bytes += "data"; little(64, 4);
    for (int index = 0; index < 32; ++index) little(static_cast<std::uint32_t>(sample), 2);
    std::ofstream(file, std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return success(store.importContent(storage::ContentKind::audio, file));
}

std::string save(storage::ProjectStore& store, const project::Project& model, std::optional<std::string> expected)
{
    return success(store.save({ std::make_shared<const project::Project>(model), "merge-test", 0 }, std::move(expected))).documentHash;
}

const version::Author author { "병합 검증", "test@example.invalid" };

void run()
{
    const auto temp = fs::temp_directory_path() / ("ayotbi-merge-" + std::to_string(std::random_device {}()));
    fs::create_directory(temp);
    const auto root = fs::canonical(temp);
    struct Cleanup { fs::path path; ~Cleanup() { std::error_code ignored; fs::remove_all(path, ignored); } } cleanup { root };

    storage::ProjectStore leftStore(root);
    version::GitRepository leftRepository(root);
    project::Project base;
    base.id = "merge-song"; base.name = "기준";
    base.tracks.emplace("track", project::Track { "보컬" });
    base.tracks.emplace("other", project::Track { "악기" });
    base.trackOrder = { "track", "other" };
    base.routes.emplace("out-track", project::Route { "track" });
    base.routes.emplace("out-other", project::Route { "other" });
    const auto initialDoc = save(leftStore, base, {});
    success(leftRepository.initialise());
    const auto initial = success(leftRepository.commitSaved({ initialDoc, "main", "기준", {}, author }));
    success(leftRepository.createBranch({ "variation/한글", "main", initial.commit }));
    const auto right = success(leftRepository.prepareWorkspace("variation/한글", initial.commit));
    storage::ProjectStore rightStore(right.folder);
    version::GitRepository rightRepository(right.folder);

    auto leftModel = base;
    leftModel.name = "현재 편집"; leftModel.tracks.at("track").gainDb = -3;
    const auto leftDoc = save(leftStore, leftModel, initialDoc);
    const auto leftHead = success(leftRepository.commitSaved({ leftDoc, "main", "현재", initial.commit, author }));
    auto rightModel = base;
    rightModel.tracks.at("track").gainDb = -6; rightModel.tracks.at("other").pan = 0.5;
    const auto digest = addWave(rightStore, root / "variation.wav", 1500);
    rightModel.assets.emplace(digest, project::AudioAsset { 48000, 1, { 32 } });
    rightModel.audioClips.emplace("new-clip", project::AudioClip { "other", digest, {}, {}, { 32 } });
    const auto rightDoc = save(rightStore, rightModel, right.stored.documentHash);
    const auto rightHead = success(rightRepository.commitSaved({ rightDoc, "variation/한글", "상대", initial.commit, author }));

    leftModel.masterGainDb = -9;
    const auto wip = save(leftStore, leftModel, leftDoc);
    const auto index = storage::detail::readText(root / ".git/index");
    const auto comparison = success(leftRepository.compareVersions(initial.commit, leftHead.commit));
    require(comparison.changes.size() == 2, "Committed comparison used a working draft");
    const version::MergeRequest request { { "main", leftHead.commit }, { "variation/한글", rightHead.commit }, {} };
    const auto conflicted = success(leftRepository.previewMerge(request));
    require(conflicted.baseCommit == initial.commit && !conflicted.result.project && conflicted.result.conflicts.size() == 1
        && conflicted.result.conflicts.front().path == "/tracks/track/gainDb", "Merge preview did not bind the common ancestor and conflicting property");
    failure(leftRepository.prepareMerge(request), "merge_conflicts");

    auto selected = request;
    selected.resolutions.push_back({ "/tracks/track/gainDb", project::MergeSide::right });
    const auto object = root / ".git/lfs/objects" / digest.substr(0, 2) / digest.substr(2, 2) / digest;
    fs::rename(object, object.string() + ".test-backup");
    failure(leftRepository.prepareMerge(selected), "merge_media_missing");
    fs::rename(object.string() + ".test-backup", object);

    auto candidate = success(leftRepository.prepareMerge(selected));
    const auto candidatePath = candidate->folder();
    require(candidate->stored().project.masterGainDb == 0 && candidate->stored().project.name == leftModel.name
        && candidate->stored().project.tracks.at("track").gainDb == -6
        && candidate->stored().project.tracks.at("other").pan == 0.5, "Candidate includes WIP or lost an independent edit");
    success(storage::ProjectStore(candidatePath).validateContent(candidate->stored().project));
    const auto merged = success(leftRepository.publishMerge(*candidate, "merge/결과", author, "두 버전 병합"));
    require(!merged.indexSynchronized && success(leftRepository.status()).head == leftHead.commit
        && success(rightRepository.status()).head == rightHead.commit && success(leftStore.load()).documentHash == wip
        && storage::detail::readText(root / ".git/index") == index, "Publishing moved a parent or changed the worktree/index");
    failure(leftRepository.publishMerge(*candidate, "merge/결과", author, "기존 이름 재사용"), "git_branch_exists");
    const auto output = success(leftRepository.prepareWorkspace(merged.branch, merged.commit));
    const auto history = success(version::GitRepository(output.folder).history());
    require(!history.empty() && history.front().commit == merged.commit && history.front().parents == std::vector<std::string> { leftHead.commit, rightHead.commit },
        "Merge commit does not have both pinned parents in order");
    require(output.stored.project == candidate->stored().project, "Opened merge workspace differs from the verified candidate");
    candidate.reset();
    require(!fs::exists(candidatePath), "Owned candidate was not cleaned");

    const auto past = success(leftRepository.createBranch({ "past", "main", leftHead.commit, initial.commit }));
    require(past.head == initial.commit && success(leftRepository.prepareWorkspace(past.name, past.head)).stored.project == base,
        "Historical version was not reopened from the selected commit");
    failure(leftRepository.createBranch({ "not-in-history", "main", leftHead.commit, rightHead.commit }), "git_history_scope");

    candidate = success(leftRepository.prepareMerge(selected));
    auto modified = candidate->stored().project;
    modified.name = "검증 뒤 변경";
    storage::ProjectStore changed(candidate->folder());
    save(changed, modified, candidate->stored().documentHash);
    failure(leftRepository.publishMerge(*candidate, "rejected-document", author, "변경 후보"), "stale_document");

    candidate = success(leftRepository.prepareMerge(selected));
    std::optional<version::CommitResult> newer;
    failure(leftRepository.publishMerge(*candidate, "rejected-ref", author, "오래된 후보", {}, [&](version::CommitStage stage) {
        if (stage == version::CommitStage::objectWritten)
            newer = success(rightRepository.commitSaved({ rightDoc, "variation/한글", "부모 경합", rightHead.commit, author }));
    }), "stale_head");
    require(newer && success(rightRepository.status()).head == newer->commit
        && !std::holds_alternative<std::string>(leftRepository.branchHead("rejected-ref"))
        && !std::holds_alternative<std::string>(leftRepository.branchHead("rejected-document")), "Failed merge exposed a result or rolled back a competing parent");
    require(success(leftStore.load()).documentHash == wip && storage::detail::readText(root / ".git/index") == index, "Failed merge changed current work");
}
}

int main()
{
    try {
        run();
        std::cout << checks << " Git merge conditions passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Git merge failed after " << checks << " conditions: " << error.what() << '\n';
        return 1;
    }
}
