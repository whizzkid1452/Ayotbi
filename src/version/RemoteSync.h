#pragma once

#include "GitRepository.h"

namespace ayotbi::version {

struct RemoteLink {
    std::string origin, projectId, branch;
    std::string githubRepository;
    bool operator==(const RemoteLink&) const = default;
};

struct RemoteAccess {
    RemoteLink link;
    std::string token;
};

enum class RemoteStage { git, media, verification };

struct RemoteTransferOptions {
    std::function<bool()> cancelled;
    std::function<void(RemoteStage)> onStage;
};

struct RemoteVersion {
    std::string commit;
    std::filesystem::path folder;
    std::optional<std::pair<int, int>> incomingOutgoing;
};

[[nodiscard]] bool validGitHubRepository(const std::string&);
[[nodiscard]] bool validRemoteOrigin(const std::string&);
[[nodiscard]] storage::StoreResult<std::optional<RemoteLink>> readRemoteLink(const std::filesystem::path&);
[[nodiscard]] storage::StoreResult<std::monostate> saveRemoteLink(const std::filesystem::path&, const RemoteLink&);
[[nodiscard]] storage::StoreResult<RemoteVersion> pushRemote(const std::filesystem::path&, const RemoteAccess&, const RemoteTransferOptions& = {});
[[nodiscard]] storage::StoreResult<RemoteVersion> fetchRemote(const std::filesystem::path&, const RemoteAccess&, const RemoteTransferOptions& = {});
// The first half of a pull: a fetch that also downloads the media of the fetched commit when it brings anything new,
// so that commit can then be merged into or replace the current branch (GitRepository::fastForward, mergeIntoBranch).
[[nodiscard]] storage::StoreResult<RemoteVersion> fetchRemoteForPull(const std::filesystem::path&, const RemoteAccess&, const RemoteTransferOptions& = {});
// The local ref that mirrors the remote branch after a fetch.
[[nodiscard]] std::string trackingReference(const RemoteLink&);
// Commits only on the fetched remote branch (incoming) and only on HEAD (outgoing). Empty before the first fetch.
// Local only: it compares with the last fetched state and never contacts the server.
[[nodiscard]] storage::StoreResult<std::optional<std::pair<int, int>>> trackingCounts(const std::filesystem::path& folder, const RemoteLink&);
[[nodiscard]] storage::StoreResult<RemoteVersion> pullRemote(const std::filesystem::path& destination, const RemoteAccess&, const RemoteTransferOptions& = {});

}
