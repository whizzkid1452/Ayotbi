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

// Blocking filesystem work for a worker/control thread. Each operation obtains
// a process-wide advisory lock shared by all cooperating project store writers.
class ProjectStore {
public:
    explicit ProjectStore(std::filesystem::path root);
    [[nodiscard]] StoreResult<std::string> importContent(ContentKind, const std::filesystem::path& source,
        const std::function<bool()>& cancelled = {});
    [[nodiscard]] StoreResult<std::string> importPluginState(std::span<const char> bytes);
    [[nodiscard]] StoreResult<StoredProject> load();
    [[nodiscard]] StoreResult<SaveResult> save(const project::ProjectSnapshot&,
        std::optional<std::string> expectedDocumentHash,
        const std::function<void(SaveStage)>& observer = {});
    [[nodiscard]] std::filesystem::path contentPath(ContentKind, const std::string& hash) const;
private:
    void prepare() const;
    [[nodiscard]] StoreResult<project::Project> validateDocument(const std::string&) const;
    std::filesystem::path root_;
};
}
