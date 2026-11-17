#include "DesktopController.h"

#include <algorithm>

namespace ayotbi::desktop {
namespace {

juce::String tr(const char* text) { return juce::String::fromUTF8(text); }

std::filesystem::path path(const juce::File& folder)
{
    const auto text = folder.getFullPathName().toStdString();
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

template<class Job> auto withRepository(const juce::File& folder, Job&& job) -> decltype(job(std::declval<version::GitRepository&>()))
{
    try {
        version::GitRepository repository(path(folder));
        return job(repository);
    } catch (const std::exception& error) {
        return storage::StoreError { "version_review", error.what(), {} };
    }
}

}

void DesktopController::changedVersionReview(juce::String status)
{
    versionReviewStatus_ = std::move(status);
    ++versionReviewRevision_;
    changed(versionReviewStatus_);
}

void DesktopController::clearVersionReview()
{
    versionComparison_.reset();
    mergePreview_.reset();
    mergeCommit_.reset();
    versionReviewStatus_.clear();
    ++versionReviewRevision_;
}

void DesktopController::compareWorkingVersion()
{
    if (busy() || editingLocked() || inputActive() || recoveryWriting_ || !versionRepository_ || !versionRepository_->head) return;

    clearVersionReview();
    busy_ = true;
    const auto folder = folder_;
    const auto source = snapshot();
    const auto head = *versionRepository_->head;
    changedVersionReview(tr("현재 편집과 HEAD를 비교합니다…"));

    io_.addJob([target = std::weak_ptr(completion_), folder, source, head, lifetime = cancelled_] {
        auto result = withRepository(folder, [&](version::GitRepository& repository) {
            return repository.compareWorkingVersion(head, *source.project, [lifetime] { return lifetime->load(); });
        });
        post(target, [folder, source, completed = std::move(result)](DesktopController& self) mutable {
            self.busy_ = false;
            if (self.folder_ != folder || self.snapshot().generation != source.generation) return;

            if (self.snapshot().revision != source.revision) {
                self.changedVersionReview(tr("비교하는 동안 편집이 바뀌었습니다. 변경 비교를 다시 실행해주세요."));
                return;
            }
            if (const auto* error = std::get_if<storage::StoreError>(&completed)) {
                self.changedVersionReview(tr(error->message.c_str()));
                return;
            }

            self.versionComparison_ = std::get<version::VersionComparison>(std::move(completed));
            self.changedVersionReview(tr("현재 편집 비교 완료 · 속성 변경 ") + juce::String(self.versionComparison_->changes.size()) + tr("개"));
        });
    });
}

void DesktopController::compareVersions(std::string before, std::string after)
{
    if (busy() || editingLocked() || inputActive() || recoveryWriting_) return;

    clearVersionReview();
    busy_ = true;
    const auto folder = folder_;
    const auto generation = snapshot().generation;
    changedVersionReview(tr("두 커밋의 음악 객체를 읽고 있습니다…"));

    io_.addJob([target = std::weak_ptr(completion_), folder, generation, before, after, lifetime = cancelled_] {
        auto result = withRepository(folder, [&](version::GitRepository& repository) {
            return repository.compareVersions(before, after, [lifetime] { return lifetime->load(); });
        });
        post(target, [folder, generation, completed = std::move(result)](DesktopController& self) mutable {
            self.busy_ = false;
            if (self.folder_ != folder || self.snapshot().generation != generation) return;

            if (const auto* error = std::get_if<storage::StoreError>(&completed)) { self.changedVersionReview(tr(error->message.c_str())); return; }
            self.versionComparison_ = std::get<version::VersionComparison>(std::move(completed));
            self.changedVersionReview(tr("커밋 비교 완료 · 속성 변경 ") + juce::String(self.versionComparison_->changes.size()) + tr("개"));
        });
    });
}

void DesktopController::previewVersionMerge(std::string sourceBranch)
{
    if (!versionRepository_ || !versionRepository_->head) {
        changedVersionReview(tr("현재 브랜치의 저장 버전을 먼저 확인해주세요."));
        return;
    }

    version::MergeRequest request { { versionRepository_->branch, *versionRepository_->head }, { std::move(sourceBranch), {} }, {} };
    for (const auto& branch : branches_)
        if (branch.name == request.right.name) request.right.commit = branch.head;
    startMergePreview(std::move(request));
}

void DesktopController::resolveVersionMerge(project::MergeResolution resolution)
{
    if (!mergePreview_) {
        changedVersionReview(tr("병합 미리보기에서 충돌을 확인해주세요."));
        return;
    }

    const auto& conflicts = mergePreview_->result.conflicts;
    const auto selected = std::find_if(conflicts.begin(), conflicts.end(), [&](const auto& conflict) { return conflict.path == resolution.path; });
    if (selected == conflicts.end()) {
        changedVersionReview(tr("현재 목록에 표시된 충돌 경로를 입력해주세요."));
        return;
    }
    if (std::holds_alternative<std::vector<project::Id>>(resolution.selection) && selected->reason != "order_context") {
        changedVersionReview(tr("직접 입력한 순서는 순서 충돌에서만 사용할 수 있습니다."));
        return;
    }

    auto request = mergePreview_->request;
    std::erase_if(request.resolutions, [&](const auto& choice) { return choice.path == resolution.path; });
    request.resolutions.push_back(std::move(resolution));
    startMergePreview(std::move(request));
}

void DesktopController::startMergePreview(version::MergeRequest request)
{
    if (busy() || editingLocked() || inputActive() || recoveryWriting_) return;

    clearVersionReview();
    busy_ = true;
    const auto folder = folder_;
    const auto generation = snapshot().generation;
    changedVersionReview(tr("공통 기준과 두 커밋을 비교합니다…"));

    io_.addJob([target = std::weak_ptr(completion_), folder, generation, pending = std::move(request), lifetime = cancelled_]() mutable {
        auto result = withRepository(folder, [&](version::GitRepository& repository) -> storage::StoreResult<version::MergePreview> {
            if (pending.right.commit.empty()) {
                const auto head = repository.branchHead(pending.right.name);
                if (const auto* error = std::get_if<storage::StoreError>(&head)) return *error;
                pending.right.commit = std::get<std::string>(head);
            }
            return repository.previewMerge(pending, [lifetime] { return lifetime->load(); });
        });
        post(target, [folder, generation, completed = std::move(result)](DesktopController& self) mutable {
            self.busy_ = false;
            if (self.folder_ != folder || self.snapshot().generation != generation) return;

            if (const auto* error = std::get_if<storage::StoreError>(&completed)) { self.changedVersionReview(tr(error->message.c_str())); return; }
            self.mergePreview_ = std::get<version::MergePreview>(std::move(completed));
            const auto& preview = self.mergePreview_->result;
            self.changedVersionReview(preview.project ? (self.pullMergePending() ? tr("병합 문서 검증 완료 · 병합 커밋을 만들 수 있습니다.")
                                                                             : tr("병합 문서 검증 완료 · 새 브랜치에 기록할 수 있습니다."))
                : tr("충돌 ") + juce::String(preview.conflicts.size()) + tr("개 · 문제 ") + juce::String(preview.issues.size()) + tr("개 · 선택 후 다시 검사"));
        });
    });
}

void DesktopController::commitVersionMerge(std::string resultBranch, version::Author author, std::string message)
{
    if (busy() || editingLocked() || inputActive() || recoveryWriting_) return;
    if (playing() || hasPendingMidiBackup()) { changedVersionReview(tr("재생을 정지하고 보존 중인 MIDI 원본을 내보낸 뒤 기록해주세요.")); return; }
    if (!mergePreview_ || !mergePreview_->result.project) { changedVersionReview(tr("충돌을 해결해 유효한 후보를 먼저 확인해주세요.")); return; }

    mergeCommit_.reset();
    busy_ = true;
    versionWriting_ = true;
    const auto folder = folder_;
    const auto request = mergePreview_->request;
    changedVersionReview(tr("병합 후보에 필요한 음원과 플러그인 상태를 준비합니다…"));

    io_.addJob([target = std::weak_ptr(completion_), folder, request, targetBranch = std::move(resultBranch),
        commitAuthor = std::move(author), commitMessage = std::move(message), lifetime = cancelled_] {
        auto result = withRepository(folder, [&](version::GitRepository& repository) {
            return repository.prepareMerge(request, [lifetime] { return lifetime->load(); });
        });
        post(target, [folder, prepared = std::move(result), targetBranch, commitAuthor, commitMessage](DesktopController& self) mutable {
            if (const auto* error = std::get_if<storage::StoreError>(&prepared)) {
                self.busy_ = false;
                self.versionWriting_ = false;
                self.changedVersionReview(tr(error->message.c_str()));
                return;
            }

            auto candidate = std::get<std::shared_ptr<const version::MergeCandidate>>(std::move(prepared));
            try {
                juce::ScopedValueSetter<bool> preparing(self.preparingRuntime_, true);
                const auto store = std::make_shared<storage::ProjectStore>(candidate->folder());
                session::ProjectSession validated(candidate->stored().project, juce::Uuid().toString().toStdString(),
                    [&self, store](const project::ProjectSnapshot& source) { return self.prepareRuntime(source, *store); });
            } catch (const std::exception& error) {
                self.io_.addJob([ownedCandidate = std::move(candidate)]() mutable { ownedCandidate.reset(); });
                self.busy_ = false;
                self.versionWriting_ = false;
                self.changedVersionReview(tr("실행 후보 검증 실패 · 현재 편집 유지 · ") + tr(error.what()));
                return;
            }

            self.changedVersionReview(tr("실행 후보 확인 · 두 부모 참조를 비교해 새 버전을 기록합니다…"));
            self.io_.addJob([receiver = std::weak_ptr(self.completion_), folder, validated = std::move(candidate), targetBranch,
                commitAuthor, commitMessage, publishLifetime = self.cancelled_] {
                auto published = withRepository(folder, [&](version::GitRepository& repository) {
                    return repository.publishMerge(*validated, targetBranch, commitAuthor, commitMessage, [publishLifetime] { return publishLifetime->load(); });
                });
                post(receiver, [completed = std::move(published)](DesktopController& owner) mutable {
                    owner.busy_ = false;
                    owner.versionWriting_ = false;
                    if (const auto* error = std::get_if<storage::StoreError>(&completed)) {
                        owner.changedVersionReview(tr(error->message.c_str()));
                        return;
                    }

                    owner.mergeCommit_ = std::get<version::CommitResult>(std::move(completed));
                    const auto& committed = *owner.mergeCommit_;
                    owner.changedVersionReview(tr("병합 버전 기록 완료 · ") + tr(committed.branch.c_str()) + " · " + juce::String(committed.commit.substr(0, 12)));
                    owner.refreshBranches();
                });
            });
        });
    });
}

}
