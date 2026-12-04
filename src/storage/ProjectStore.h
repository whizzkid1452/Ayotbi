#pragma once

#include "project/Editor.h"

#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <variant>

namespace ayotbi::storage {
enum class ContentKind { audio, pluginState };
enum class SaveStage { snapshotPrepared, journalWritten, documentStaged, documentPublished, journalCleared };
struct StoreError {
    std::string code;
    std::string message;
    project::ValidationIssues issues;
};
template <typename T>
using StoreResult = std::variant<T, StoreError>;
struct StoredProject {
    project::Project project;
    std::string documentHash;
    bool recovered = false;
};
struct SaveResult { std::string documentHash; };
struct MissingAudio {
    std::string hash;
    project::AudioAsset asset;
    std::vector<std::string> tracks;
};

struct MissingAudioReport {
    std::string documentHash;
    std::vector<MissingAudio> assets;
};

struct ProjectIdentity {
    project::Id id;
    std::string name;
};

struct ArchivedAudio {
    std::string hash;
    std::uintmax_t bytes = 0;
};

struct CacheCollection { std::size_t files = 0; std::uintmax_t bytes = 0; };

// Blocking filesystem work for a worker/control thread. Each operation obtains
// a process-wide advisory lock shared by all cooperating project store writers.
class ProjectStore {
public:
    explicit ProjectStore(std::filesystem::path root);
    [[nodiscard]] StoreResult<std::string> importContent(ContentKind, const std::filesystem::path& source,
        const std::function<bool()>& cancelled = {});
    [[nodiscard]] StoreResult<std::string> importPluginState(std::span<const char> bytes);
    [[nodiscard]] StoreResult<StoredProject> load();
    [[nodiscard]] StoreResult<MissingAudioReport> missingAudio();
    [[nodiscard]] StoreResult<std::monostate> relinkAudio(const std::string& hash, const std::filesystem::path& candidate,
        const std::string& expectedDocumentHash, const std::function<bool()>& cancelled = {});
    [[nodiscard]] StoreResult<std::filesystem::path> pack(const std::filesystem::path& destination,
        const std::string& expectedDocumentHash, const std::function<bool()>& cancelled = {},
        const std::optional<ProjectIdentity>& identity = {});
    [[nodiscard]] StoreResult<std::filesystem::path> packSnapshot(const std::filesystem::path& destination,
        const project::ProjectSnapshot& snapshot, const ProjectIdentity& identity, const std::function<bool()>& cancelled = {});
    [[nodiscard]] StoreResult<std::vector<ArchivedAudio>> archivedAudio();
    [[nodiscard]] StoreResult<CacheCollection> quarantineUnusedAudio(std::set<std::string> protectedHashes,
        const std::function<StoreResult<std::set<std::string>>()>& trackedAudio);
    [[nodiscard]] StoreResult<std::monostate> restoreArchivedAudio(const std::string& hash);
    [[nodiscard]] StoreResult<std::monostate> validateContent(const project::Project&, bool verifyHashes = true) const;
    [[nodiscard]] StoreResult<std::monostate> copyProjectContentTo(ProjectStore& destination,
        const std::vector<std::shared_ptr<const project::Project>>& projects, const std::function<bool()>& cancelled) const;
    [[nodiscard]] StoreResult<CacheCollection> collectLocalCache(const std::set<std::string>& protectedSnapshots,
        const std::vector<std::shared_ptr<const project::Project>>& protectedProjects = {});
    [[nodiscard]] StoreResult<SaveResult> save(const project::ProjectSnapshot&,
        std::optional<std::string> expectedDocumentHash,
        const std::function<void(SaveStage)>& observer = {});
    [[nodiscard]] std::filesystem::path contentPath(ContentKind, const std::string& hash) const;
private:
    void prepare() const;
    [[nodiscard]] StoreResult<std::filesystem::path> packDocument(const std::filesystem::path& destination, project::Project project,
        std::string document, const std::optional<ProjectIdentity>& identity, const std::function<bool()>& cancelled);
    [[nodiscard]] StoreResult<project::Project> validateDocument(const std::string&, bool verifyHashes = true) const;
    std::filesystem::path root_;
};
}
