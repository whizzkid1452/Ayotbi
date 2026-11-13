#include "DesktopController.h"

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
        const auto root = folder.getFullPathName().toStdString();
        auto result = [&]() -> storage::StoreResult<version::GraphPage> {
            try {
                version::GitRepository repository(std::filesystem::path(std::u8string(root.begin(), root.end())));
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
            const auto root = folder.getFullPathName().toStdString();
            version::GitRepository repository(std::filesystem::path(std::u8string(root.begin(), root.end())));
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

}
