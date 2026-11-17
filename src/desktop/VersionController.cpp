#include "DesktopController.h"
#include "storage/JuceFilePath.h"
#include "ScmChanges.h"

namespace ayotbi::desktop {
namespace {
struct VersionUpdate {
    std::optional<version::RepositoryStatus> repository;
    std::vector<version::HistoryEntry> history;
    version::GraphPage graph;
    std::optional<version::CommitResult> commit;
    std::optional<storage::StoreError> error;
};
template <typename T> T value(storage::StoreResult<T> result)
{
    if (const auto* error = std::get_if<storage::StoreError>(&result)) throw *error;
    return std::get<T>(std::move(result));
}
}

void DesktopController::refreshVersions() { startVersionJob(false); }
void DesktopController::initialiseVersions() { startVersionJob(true); }

void DesktopController::selectVersionGraphReference(std::string reference)
{
    readVersionGraph(std::move(reference), false);
}

void DesktopController::loadMoreVersions()
{
    if (versionGraph_.hasMore) readVersionGraph(versionGraphReference_, true);
}

void DesktopController::readVersionGraph(std::string reference, bool append)
{
    if (busy() || editingLocked() || inputActive() || !versionRepository_ || !versionRepository_->head) return;

    const auto folder = folder_;
    const auto generation = snapshot().generation;
    const auto offset = append ? versionGraph_.entries.size() : 0;
    const auto expected = append ? versionGraph_.references : std::vector<version::GraphReference> {};
    busy_ = true;
    changed(juce::String::fromUTF8("Git 그래프를 읽습니다…"));
    io_.addJob([target = std::weak_ptr(completion_), folder, generation, offset, expected, reference = std::move(reference)] {
        auto result = [&]() -> storage::StoreResult<version::GraphPage> {
            try {
                version::GitRepository repository(storage::filePath(folder));
                return repository.graphHistory(80, offset, reference, expected);
            } catch (const std::exception& error) {
                return storage::StoreError { "git_graph", error.what(), {} };
            }
        }();
        post(target, [folder, generation, offset, reference, result = std::move(result)](DesktopController& self) {
            self.busy_ = false;
            if (self.folder_ != folder || self.snapshot().generation != generation) return;

            if (const auto* error = std::get_if<storage::StoreError>(&result)) {
                if (error->code == "git_graph_changed") self.versionGraph_.hasMore = false;
                self.versionStatus_ = juce::String::fromUTF8(error->message.c_str());
                self.changed(self.versionStatus_);
                return;
            }

            auto& page = std::get<version::GraphPage>(result);
            if (offset) {
                auto& graph = self.versionGraph_;
                graph.entries.insert(graph.entries.end(), page.entries.begin(), page.entries.end());
                graph.hasMore = page.hasMore;
            } else {
                self.versionGraph_ = std::move(page);
                self.versionGraphReference_ = reference;
            }

            self.versionStatus_ = juce::String::fromUTF8("그래프 · 커밋 ") + juce::String(self.versionGraph_.entries.size())
                + juce::String::fromUTF8("개");
            self.changed(self.versionStatus_);
        });
    });
}

void DesktopController::commitVersion(version::Author author, std::string message)
{
    if (!versionRepository_ || !versionRepository_->initialised) { changed(juce::String::fromUTF8("먼저 버전 저장소를 초기화해주세요.")); return; }
    if (!documentHash_) { changed(juce::String::fromUTF8("먼저 프로젝트를 저장해주세요.")); return; }
    startVersionJob(false, version::CommitRequest { *documentHash_, versionRepository_->branch, std::move(message), versionRepository_->head, std::move(author) });
}

void DesktopController::saveAndCommitVersion(version::Author author, std::string message)
{
    if (!versionRepository_ || !versionRepository_->initialised) return;

    if (!dirty() && documentHash_) {
        commitVersion(std::move(author), std::move(message));
        return;
    }

    const auto branch = versionRepository_->branch;
    const auto head = versionRepository_->head;
    save([this, branch, head, author = std::move(author), message = std::move(message)](const storage::SavedProjectSnapshot& saved) {
        if (dirty() || !saved.matches(snapshot())) {
            changed(juce::String::fromUTF8("저장 중 편집이 바뀌었습니다. 버전 기록을 다시 실행해주세요."));
            return;
        }

        startVersionJob(false, version::CommitRequest { saved.documentHash, branch, message, head, author });
    });
}

void DesktopController::startVersionJob(bool initialise, std::optional<version::CommitRequest> commit)
{
    if (busy() || editingLocked() || inputActive() || recoveryWriting_) return;
    const bool writing = initialise || commit.has_value();
    if (writing && (dirty() || !documentHash_)) {
        versionStatus_ = juce::String::fromUTF8("프로젝트를 먼저 저장해주세요. 같은 저장 시점만 버전으로 기록합니다."); changed(versionStatus_); return;
    }
    if (writing && hasPendingMidiBackup()) { changed(juce::String::fromUTF8("보존 중인 MIDI 원본을 먼저 내보내주세요.")); return; }
    if (writing) stop();
    busy_ = true; versionWriting_ = writing;
    versionStatus_ = writing ? juce::String::fromUTF8("저장 스냅샷과 Git·LFS를 처리합니다…") : juce::String::fromUTF8("버전 이력을 읽습니다…"); changed(versionStatus_);
    const auto source = snapshot(); const auto folder = folder_;
    io_.addJob([target = std::weak_ptr(completion_), folder, source, initialise, commit, lifetime = cancelled_] {
        VersionUpdate result;
        try {
            version::GitRepository repository(storage::filePath(folder));
            if (initialise) result.repository = value(repository.initialise());
            if (commit) result.commit = value(repository.commitSaved(*commit, [lifetime] { return lifetime->load(); }));
            result.repository = value(repository.status());
            if (result.repository->initialised) result.history = value(repository.history());
            if (result.repository->head) result.graph = value(repository.graphHistory());
        } catch (const storage::StoreError& error) { result.error = error; }
        catch (const std::exception& error) { result.error = storage::StoreError { "git_job", error.what(), {} }; }
        post(target, [source, folder, result = std::move(result)](DesktopController& self) {
            self.busy_ = false; self.versionWriting_ = false;
            if (self.folder_ != folder || self.snapshot().generation != source.generation) return;
            if (result.repository) self.versionRepository_ = result.repository;
            else if (result.error) self.versionRepository_.reset();
            self.versionHistory_ = result.history;
            self.versionGraph_ = std::move(result.graph);
            self.versionGraphReference_.clear();
            if (result.commit) {
                self.versionStatus_ = juce::String::fromUTF8("저장 버전 기록 완료 · ") + juce::String(result.commit->commit.substr(0, 12));
                if (!result.commit->notice.empty()) self.versionStatus_ += "\n" + juce::String::fromUTF8(result.commit->notice.c_str());
                if (result.error) self.versionStatus_ += juce::String::fromUTF8("\n이력 새로고침 실패: ") + juce::String::fromUTF8(result.error->message.c_str());
            } else if (result.error) self.versionStatus_ = juce::String::fromUTF8(result.error->message.c_str());
            else self.versionStatus_ = result.repository && result.repository->initialised ? juce::String::fromUTF8("버전 저장소 준비됨 · 이력 ")
                + juce::String(result.history.size()) + juce::String::fromUTF8("개") : juce::String::fromUTF8("프로젝트 저장 후 버전 저장소를 초기화해주세요.");
            self.changed(self.versionStatus_);
        });
    });
}

void DesktopController::loadVersionAuthor()
{
    if (versionAuthorLoading_ || !versionRepository_ || !versionRepository_->initialised) return;

    versionAuthorLoading_ = true;
    const auto folder = folder_;
    scm_.addJob([target = std::weak_ptr(completion_), folder] {
        auto result = [&]() -> storage::StoreResult<std::optional<version::Author>> {
            try { return version::GitRepository(storage::filePath(folder)).configuredAuthor(); }
            catch (const std::exception& error) { return storage::StoreError { "git_author", error.what(), {} }; }
        }();
        post(target, [folder, result = std::move(result)](DesktopController& self) {
            self.versionAuthorLoading_ = false;
            if (self.folder_ != folder) return;
            self.versionAuthorLoaded_ = true;
            if (const auto* author = std::get_if<std::optional<version::Author>>(&result)) self.versionAuthor_ = *author;
            if (self.onChange) self.onChange();
        });
    });
}

void DesktopController::setVersionAuthor(version::Author author, std::function<void(bool)> completion)
{
    const auto folder = folder_;
    scm_.addJob([target = std::weak_ptr(completion_), folder, author, completion = std::move(completion)] {
        auto result = [&]() -> storage::StoreResult<std::monostate> {
            try { return version::GitRepository(storage::filePath(folder)).setAuthor(author); }
            catch (const std::exception& error) { return storage::StoreError { "git_author", error.what(), {} }; }
        }();
        post(target, [folder, author, completion, result = std::move(result)](DesktopController& self) {
            if (self.folder_ != folder) return;
            const auto* error = std::get_if<storage::StoreError>(&result);
            if (error) self.versionStatus_ = juce::String::fromUTF8(error->message.c_str());
            else {
                self.versionAuthor_ = author;
                self.versionAuthorLoaded_ = true;
                self.versionStatus_ = juce::String::fromUTF8("이 저장소의 작성자를 저장했습니다.");
            }
            self.changed(self.versionStatus_);
            if (completion) completion(error == nullptr);
        });
    });
}

std::optional<DesktopController::WorkingKey> DesktopController::workingKey() const
{
    if (!versionRepository_ || !versionRepository_->head) return {};
    const auto source = snapshot();
    return WorkingKey { source.generation, source.revision, *versionRepository_->head };
}

bool DesktopController::workingChangesCurrent() const
{
    const auto key = workingKey();
    return key && workingKey_ == key;
}

void DesktopController::refreshWorkingChanges()
{
    const auto key = workingKey();
    if (!key) {
        if (!workingChanges_.empty() || workingKey_) {
            workingChanges_.clear();
            workingKey_.reset();
            ++workingChangesRevision_;
        }
        return;
    }
    if (workingKey_ == key || workingPending_ == key || workingPending_) return;

    workingPending_ = key;
    const auto folder = folder_;
    const auto source = snapshot();
    scm_.addJob([target = std::weak_ptr(completion_), folder, source, key = *key, lifetime = cancelled_] {
        auto result = [&]() -> storage::StoreResult<version::VersionComparison> {
            try {
                return version::GitRepository(storage::filePath(folder)).compareWorkingVersion(key.head, *source.project,
                    [lifetime] { return lifetime->load(); });
            } catch (const std::exception& error) { return storage::StoreError { "git_changes", error.what(), {} }; }
        }();
        post(target, [folder, key, result = std::move(result)](DesktopController& self) mutable {
            self.workingPending_.reset();
            if (self.folder_ != folder) return;
            if (auto* comparison = std::get_if<version::VersionComparison>(&result)) {
                self.workingChanges_ = std::move(comparison->changes);
                self.workingKey_ = key;
                ++self.workingChangesRevision_;
                if (self.onChange) self.onChange();
            }
            // A newer edit may have arrived while this ran; the next refresh picks it up.
        });
    });
}

void DesktopController::discardWorkingChange(std::optional<project::MusicObject> object)
{
    if (busy() || editingLocked() || inputActive() || !versionRepository_ || !versionRepository_->head) return;

    const auto folder = folder_;
    const auto head = *versionRepository_->head;
    const auto source = snapshot();
    scm_.addJob([target = std::weak_ptr(completion_), folder, head, source, object] {
        auto result = [&]() -> storage::StoreResult<project::Project> {
            try { return version::GitRepository(storage::filePath(folder)).committedModel(head); }
            catch (const std::exception& error) { return storage::StoreError { "git_discard", error.what(), {} }; }
        }();
        post(target, [folder, head, source, object, result = std::move(result)](DesktopController& self) {
            if (self.folder_ != folder || !self.versionRepository_ || self.versionRepository_->head != head) return;
            const auto current = self.snapshot();
            if (current.generation != source.generation || current.revision != source.revision) {
                self.changed(juce::String::fromUTF8("되돌리는 동안 편집이 바뀌었습니다. 다시 시도해주세요."));
                return;
            }
            if (const auto* error = std::get_if<storage::StoreError>(&result)) {
                self.changed(juce::String::fromUTF8(error->message.c_str()));
                return;
            }
            const auto& recorded = std::get<project::Project>(result);
            auto plan = object ? planDiscard(recorded, *current.project, *object) : planDiscardAll(recorded, *current.project);
            if (plan.commands.empty()) { self.changed(juce::String::fromUTF8("되돌릴 변경이 없습니다.")); return; }
            if (self.execute(std::move(plan)))
                self.changed(juce::String::fromUTF8(object ? "변경을 HEAD로 되돌렸습니다 · 실행 취소로 다시 적용할 수 있습니다."
                                                          : "모든 변경을 HEAD로 되돌렸습니다 · 실행 취소로 다시 적용할 수 있습니다."));
        });
    });
}

}
