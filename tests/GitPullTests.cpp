#include "version/GitRepository.h"
#include "storage/FileIO.h"

#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>

// Pull into the current branch without a server: a second branch stands in for the remote and a hand-written
// remote-tracking ref stands in for what a fetch writes.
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

std::string utf8(const fs::path& path)
{
    const auto bytes = path.u8string();
    return { bytes.begin(), bytes.end() };
}

process::CommandResult git(const fs::path& root, const std::vector<std::string>& arguments)
{
    process::Command request;
    request.workingDirectory = root;
    request.environment = process::currentEnvironment();
    for (auto iterator = request.environment.begin(); iterator != request.environment.end();) {
        if (iterator->first.starts_with("GIT_")) iterator = request.environment.erase(iterator); else ++iterator;
    }
#ifdef _WIN32
    request.environment["GIT_CONFIG_GLOBAL"] = "NUL";
#else
    request.environment["GIT_CONFIG_GLOBAL"] = "/dev/null";
#endif
    request.environment["GIT_CONFIG_NOSYSTEM"] = "1";
    request.arguments = { utf8(version::discoverTools().git), "--git-dir=" + utf8(root / ".git"), "--work-tree=" + utf8(root) };
    request.arguments.insert(request.arguments.end(), arguments.begin(), arguments.end());
    return process::run(request);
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
    return success(store.save({ std::make_shared<const project::Project>(model), "pull-test", 0 }, std::move(expected))).documentHash;
}

const version::Author author { "내려받기 검증", "pull@example.invalid" };
const std::string tracking = "refs/remotes/ayotbi/test-origin/test-project/main";

void run()
{
    const auto temp = fs::temp_directory_path() / ("ayotbi-pull-" + std::to_string(std::random_device {}()));
    fs::create_directory(temp);
    const auto root = fs::canonical(temp);
    struct Cleanup { fs::path path; ~Cleanup() { std::error_code ignored; fs::remove_all(path, ignored); } } cleanup { root };

    storage::ProjectStore localStore(root);
    version::GitRepository local(root);
    project::Project base;
    base.id = "pull-song"; base.name = "기준";
    base.tracks.emplace("track", project::Track { "보컬" });
    base.tracks.emplace("other", project::Track { "악기" });
    base.trackOrder = { "track", "other" };
    base.routes.emplace("out-track", project::Route { "track" });
    base.routes.emplace("out-other", project::Route { "other" });
    auto document = save(localStore, base, {});
    success(local.initialise());
    const auto initial = success(local.commitSaved({ document, "main", "기준", {}, author }));

    // The "remote": another branch whose commits a fetch would have written to the tracking ref.
    success(local.createBranch({ "upstream", "main", initial.commit }));
    const auto upstreamWorkspace = success(local.prepareWorkspace("upstream", initial.commit));
    storage::ProjectStore upstreamStore(upstreamWorkspace.folder);
    version::GitRepository upstream(upstreamWorkspace.folder);
    auto remoteModel = base;
    remoteModel.tracks.at("track").gainDb = -6;
    const auto digest = addWave(upstreamStore, root / "remote.wav", 1500);
    remoteModel.assets.emplace(digest, project::AudioAsset { 48000, 1, { 32 } });
    remoteModel.audioClips.emplace("remote-clip", project::AudioClip { "other", digest, {}, {}, { 32 } });
    auto upstreamDocument = save(upstreamStore, remoteModel, upstreamWorkspace.stored.documentHash);
    const auto remoteFirst = success(upstream.commitSaved({ upstreamDocument, "upstream", "원격 첫 변경", initial.commit, author }));
    require(git(root, { "update-ref", tracking, remoteFirst.commit }).succeeded(), "Tracking ref fixture failed");
    require(success(local.parentHead(tracking)) == remoteFirst.commit, "Remote-tracking parent was not read");
    require(!fs::exists(localStore.contentPath(storage::ContentKind::audio, digest)), "Fixture already had the remote media locally");

    // Rejections leave the workspace and branch exactly as they were.
    auto draft = base;
    draft.name = "커밋하지 않은 편집";
    const auto draftDocument = save(localStore, draft, document);
    failure(local.fastForward({ "main", initial.commit, draftDocument }, remoteFirst.commit), "pull_working_changes");
    document = save(localStore, base, draftDocument);
    failure(local.fastForward({ "main", remoteFirst.commit, document }, remoteFirst.commit), "stale_head");
    failure(local.fastForward({ "main", initial.commit, draftDocument }, remoteFirst.commit), "stale_document");
    failure(local.fastForward({ "main", initial.commit, document }, initial.commit), "git_up_to_date");
    require(success(local.status()).head == initial.commit && success(localStore.load()).project == base, "A rejected pull changed the workspace");

    // Fast-forward: the branch moves, the saved project becomes the remote one with its media, and Git's index follows.
    const auto forwarded = success(local.fastForward({ "main", initial.commit, document }, remoteFirst.commit));
    const auto afterForward = success(local.status());
    require(forwarded.commit == remoteFirst.commit && afterForward.head == remoteFirst.commit
        && afterForward.savedSourceHash == afterForward.committedSourceHash, "Fast-forward did not move the branch and workspace together");
    require(success(localStore.load()).project == remoteModel && fs::exists(localStore.contentPath(storage::ContentKind::audio, digest)),
        "Fast-forward did not bring the remote project and media");
    require(forwarded.indexSynchronized && git(root, { "diff-index", "--cached", "--quiet", remoteFirst.commit, "--" }).succeeded(),
        "Fast-forward left Git's index on the old commit");
    document = success(localStore.load()).documentHash;

    // Diverged without conflicts: the merge commit lands on the current branch with HEAD first and the remote second.
    auto localModel = remoteModel;
    localModel.tracks.at("other").pan = 0.5;
    document = save(localStore, localModel, document);
    const auto localSecond = success(local.commitSaved({ document, "main", "로컬 변경", remoteFirst.commit, author }));
    auto upstreamModel = remoteModel;
    upstreamModel.name = "원격 이름";
    upstreamDocument = save(upstreamStore, upstreamModel, upstreamDocument);
    const auto remoteSecond = success(upstream.commitSaved({ upstreamDocument, "upstream", "원격 두 번째 변경", remoteFirst.commit, author }));
    require(git(root, { "update-ref", tracking, remoteSecond.commit }).succeeded(), "Tracking ref fixture failed");

    const version::BranchAdvance diverged { "main", localSecond.commit, document };
    failure(local.fastForward(diverged, remoteSecond.commit), "git_not_fast_forward");
    const version::MergeRequest request { { "main", localSecond.commit }, { tracking, remoteSecond.commit }, {} };
    const auto preview = success(local.previewMerge(request));
    require(preview.result.project && preview.result.conflicts.empty() && preview.baseCommit == remoteFirst.commit,
        "Independent edits from the remote did not merge cleanly");
    auto candidate = success(local.prepareMerge(request));
    success(local.importMedia(candidate->stored().project, candidate.get()));
    failure(local.mergeIntoBranch({ "other", localSecond.commit, document }, *candidate, author, "잘못된 브랜치"), "git_merge_target");
    const auto merged = success(local.mergeIntoBranch(diverged, *candidate, author, "Merge remote branch 'main'"));
    const auto parents = success(local.history(1)).front().parents;
    const auto afterMerge = success(local.status());
    require(afterMerge.head == merged.commit && parents == std::vector<std::string> { localSecond.commit, remoteSecond.commit },
        "The merge commit is not on the current branch with HEAD and the remote as parents");
    const auto mergedModel = success(localStore.load()).project;
    require(mergedModel.name == "원격 이름" && mergedModel.tracks.at("other").pan == 0.5 && afterMerge.savedSourceHash == afterMerge.committedSourceHash,
        "The workspace does not hold the merge result");
    require(success(local.branchHead("upstream")) == remoteSecond.commit && success(local.parentHead(tracking)) == remoteSecond.commit,
        "The merge moved something other than the current branch");
    failure(local.mergeIntoBranch(diverged, *candidate, author, "같은 후보 재사용"), "stale_head");
    document = success(localStore.load()).documentHash;

    // Conflicts stop in the preview until a side is chosen, then merge the same way.
    auto localGain = mergedModel;
    localGain.tracks.at("track").gainDb = -1;
    document = save(localStore, localGain, document);
    const auto localThird = success(local.commitSaved({ document, "main", "로컬 게인", merged.commit, author }));
    auto upstreamGain = upstreamModel;
    upstreamGain.tracks.at("track").gainDb = -2;
    upstreamDocument = save(upstreamStore, upstreamGain, upstreamDocument);
    const auto remoteThird = success(upstream.commitSaved({ upstreamDocument, "upstream", "원격 게인", remoteSecond.commit, author }));
    require(git(root, { "update-ref", tracking, remoteThird.commit }).succeeded(), "Tracking ref fixture failed");
    version::MergeRequest conflicted { { "main", localThird.commit }, { tracking, remoteThird.commit }, {} };
    const auto conflict = success(local.previewMerge(conflicted));
    require(!conflict.result.project && conflict.result.conflicts.size() == 1 && conflict.result.conflicts.front().path == "/tracks/track/gainDb",
        "The conflicting gain was not reported");
    failure(local.prepareMerge(conflicted), "merge_conflicts");
    conflicted.resolutions.push_back({ "/tracks/track/gainDb", project::MergeSide::right });
    candidate = success(local.prepareMerge(conflicted));
    const auto resolved = success(local.mergeIntoBranch({ "main", localThird.commit, document }, *candidate, author, "충돌 해결 병합"));
    require(success(local.status()).head == resolved.commit && success(localStore.load()).project.tracks.at("track").gainDb == -2,
        "The resolved side was not recorded on the current branch");
}

}

int main()
{
    try {
        run();
        std::cout << checks << " Git pull conditions passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Git pull failed after " << checks << " conditions: " << error.what() << '\n';
        return 1;
    }
}
