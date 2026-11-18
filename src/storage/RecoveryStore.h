#pragma once

#include "SnapshotSave.h"
#include "project/AutomationEdit.h"

namespace ayotbi::storage {
enum class RecoveryKind { modelDraft, pluginSnapshot, automationTake, midiTake };
enum class RecoveryStage { transactionBegun, rowInserted, committed };
struct RecoveryMidi { project::Id id, trackId; project::Ticks position; std::vector<char> bytes; };
struct RecoveryRecord {
    std::int64_t sequence = 0, createdMs = 0;
    project::ProjectSnapshot source;
    std::optional<std::string> baseDocumentHash;
    RecoveryKind kind = RecoveryKind::modelDraft;
    std::optional<project::AutomationTake> automation;
    std::optional<RecoveryMidi> midi;
    std::optional<StoreError> contentIssue;
};
struct RecoveryListing {
    std::vector<RecoveryRecord> records;
    std::vector<StoreError> rejected;
};

// Blocking worker-thread operations. SQLite transactions and the project writer
// lock serialize cooperating processes. No operation publishes project.json.
class RecoveryStore {
public:
    explicit RecoveryStore(std::filesystem::path root) : root_(std::move(root)) {}
    [[nodiscard]] StoreResult<RecoveryRecord> save(const RecoveryRecord&,
        const std::function<void(RecoveryStage)>& observer = {});
    [[nodiscard]] StoreResult<RecoveryListing> list();
    [[nodiscard]] StoreResult<RecoveryRecord> read(std::int64_t sequence);
    [[nodiscard]] StoreResult<RecoveryMidi> midi(std::int64_t sequence);
private:
    friend class ProjectStore;
    [[nodiscard]] StoreResult<RecoveryListing> listUnderWriterLock(bool checkContent = true);
    [[nodiscard]] StoreResult<RecoveryRecord> load(std::int64_t sequence, bool checkContent);
    std::filesystem::path root_;
};
}
