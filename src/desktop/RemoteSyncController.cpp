#include "DesktopController.h"
#include "GitHubReviews.h"

#include "../collaboration/NativeAccount.h"

namespace ayotbi::desktop {
namespace {

std::filesystem::path path(const juce::File& file)
{
    const auto text = file.getFullPathName().toStdString();
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

juce::File file(const std::filesystem::path& path)
{
    const auto text = path.u8string();
    return juce::File(juce::String::fromUTF8(reinterpret_cast<const char*>(text.data()), static_cast<int>(text.size())));
}

juce::String tr(const char* text) { return juce::String::fromUTF8(text); }

juce::String stageLabel(version::RemoteStage stage)
{
    if (stage == version::RemoteStage::media) return tr("Git LFS 미디어 전송 중…");
    if (stage == version::RemoteStage::verification) return tr("받은 문서와 미디어 검증 중…");
    return tr("원격 Git 버전 전송 중…");
}

// The credentials for one transfer: the collaboration session saved for the origin, or the GitHub CLI token.
version::RemoteAccess accessFor(const version::RemoteLink& link, const std::function<bool()>& cancelled)
{
    if (!version::validRemoteOrigin(link.origin)) throw collaboration::AccountError("invalid_origin");
    const auto token = link.githubRepository.empty()
        ? collaboration::readCredential(juce::String(link.origin)).toStdString() : githubCredential(cancelled);
    return { link, token };
}

storage::StoreError setupError(const version::RemoteLink& link, const std::exception& failure)
{
    if (dynamic_cast<const collaboration::AccountError*>(&failure))
        return std::string_view(failure.what()) == "invalid_origin"
            ? storage::StoreError { "remote_settings", "HTTPS 협업 서버 주소를 확인해주세요.", {} }
            : storage::StoreError { "remote_auth", "협업 계정과 운영체제 자격 증명 저장소를 확인해주세요.", {} };
    return storage::StoreError { "remote_operation", link.githubRepository.empty()
        ? "원격 작업을 준비하지 못했습니다." : "GitHub CLI 설치와 gh auth login 상태를 확인해주세요.", {} };
}

template <typename T> T value(storage::StoreResult<T> result)
{
    if (const auto* error = std::get_if<storage::StoreError>(&result)) throw *error;
    return std::get<T>(std::move(result));
}

enum class PullKind { upToDate, blocked, fastForward, merge, conflicts };

// What the fetch half of a pull found, decided off the message thread.
struct PullPlan {
    PullKind kind = PullKind::upToDate;
    std::string commit;
    std::optional<std::pair<int, int>> counts;
    std::optional<version::MergePreview> preview;
    std::shared_ptr<const version::MergeCandidate> candidate;
    std::optional<project::Project> project;
    std::optional<storage::StoreError> error;
};

// The result of moving the branch, and of the push that follows it in a sync.
struct PullApplied {
    std::optional<version::CommitResult> commit;
    std::optional<storage::StoredProject> stored;
    std::optional<storage::StoreError> error, pushError;
};

}

void DesktopController::loadRemoteConnection()
{
    if (busy() || inputActive()) return;

    const auto folder = folder_;
    busy_ = true;
    remoteStatus_ = tr("저장한 연결을 확인합니다…");
    changed(remoteStatus_);
    io_.addJob([target = std::weak_ptr(completion_), folder] {
        auto result = version::readRemoteLink(path(folder));
        post(target, [folder, completed = std::move(result)](DesktopController& self) {
            self.busy_ = false;
            if (self.folder_ != folder) return;
            self.remoteLinkLoaded_ = true;
            if (const auto* error = std::get_if<storage::StoreError>(&completed)) {
                self.remoteStatus_ = tr(error->message.c_str());
            } else {
                self.remoteLink_ = std::get<std::optional<version::RemoteLink>>(completed);
                ++self.remoteLinkRevision_;
                self.remoteCounts_.reset();
                self.remoteStatus_ = self.remoteLink_ ? tr("저장한 원격 연결을 읽었습니다.") : tr("저장한 원격 연결이 없습니다.");
            }

            self.changed(self.remoteStatus_);
        });
    });
}

void DesktopController::startRemoteTransfer(RemoteOperation operation, version::RemoteLink link, juce::File destination)
{
    if (busy() || inputActive() || playing() || editingLocked() || recoveryWriting_ || hasPendingMidiBackup()) {
        remoteStatus_ = tr("재생·입력·저장을 마친 뒤 원격 작업을 시작해주세요.");
        return;
    }

    const auto folder = folder_;
    auto cancellation = std::make_shared<std::atomic_bool>(false);
    remoteCancelled_ = cancellation;
    busy_ = true;
    versionWriting_ = true;
    remoteStatus_ = tr("원격 작업 준비 중…");
    changed(remoteStatus_);

    io_.addJob([target = std::weak_ptr(completion_), lifetime = cancelled_, cancellation, operation, folder,
        settings = std::move(link), destination] {
        std::optional<storage::StoreError> error;
        std::optional<version::RemoteVersion> result;
        try {
            if (operation == RemoteOperation::save) {
                const auto saved = version::saveRemoteLink(path(folder), settings);
                if (const auto* failure = std::get_if<storage::StoreError>(&saved))
                    error = *failure;
            } else {
                const auto cancelled = [lifetime, cancellation] { return lifetime->load() || cancellation->load(); };
                const auto access = accessFor(settings, cancelled);
                const version::RemoteTransferOptions options {
                    [lifetime, cancellation] { return lifetime->load() || cancellation->load(); },
                    [target, cancellation](version::RemoteStage stage) {
                        post(target, [stage, cancellation](DesktopController& self) {
                            if (self.remoteCancelled_ != cancellation) return;
                            self.remoteStatus_ = stageLabel(stage);
                            self.changed(self.remoteStatus_);
                        });
                    }
                };

                auto transfer = operation == RemoteOperation::push ? version::pushRemote(path(folder), access, options)
                    : operation == RemoteOperation::fetch ? version::fetchRemoteForPull(path(folder), access, options)
                    : version::pullRemote(path(destination), access, options);
                if (const auto* failure = std::get_if<storage::StoreError>(&transfer))
                    error = *failure;
                else
                    result = std::get<version::RemoteVersion>(std::move(transfer));
            }
        } catch (const std::exception& failure) {
            error = setupError(settings, failure);
        }

        post(target, [operation, folder, settings, result, error](DesktopController& self) {
            self.busy_ = false;
            self.versionWriting_ = false;
            self.remoteCancelled_.reset();
            if (self.folder_ != folder) return;

            if (error) {
                self.remoteStatus_ = tr(error->message.c_str());
            } else if (operation == RemoteOperation::save) {
                self.remoteLink_ = settings;
                ++self.remoteLinkRevision_;
                self.remoteStatus_ = tr("원격 연결 저장 완료");
            } else if (result) {
                const auto commit = juce::String(result->commit.substr(0, 12));
                if (operation == RemoteOperation::pull) {
                    self.pulledFolder_ = file(result->folder);
                    self.remoteStatus_ = tr("내려받기 완료 · ") + commit + "\n" + self.pulledFolder_.getFullPathName();
                } else {
                    self.remoteStatus_ = (operation == RemoteOperation::push ? tr("밀어넣기 완료 · ") : tr("참조 가져오기 완료 · ")) + commit;
                    if (result->incomingOutgoing) {
                        const auto [incoming, outgoing] = *result->incomingOutgoing;
                        self.remoteStatus_ += tr("\n가져온 참조 기준 · 들어올 커밋 ") + juce::String(incoming)
                            + tr("개 · 보낼 커밋 ") + juce::String(outgoing) + tr("개");
                    }
                }
            }

            const auto followUp = std::exchange(self.remoteFollowUp_, RemoteFollowUp::none);
            if (!error && result && result->incomingOutgoing && operation != RemoteOperation::pull) self.remoteCounts_ = result->incomingOutgoing;
            if (!error && followUp == RemoteFollowUp::pushAfterSave && operation == RemoteOperation::save) {
                self.changed(self.remoteStatus_);
                self.startRemoteTransfer(RemoteOperation::push, settings);
                return;
            }
            self.changed(self.remoteStatus_);
            if (!error && (operation == RemoteOperation::fetch || operation == RemoteOperation::push)) self.refreshVersions();
        });
    });
}

bool DesktopController::remoteTracksCurrentBranch() const
{
    return remoteLink_ && versionRepository_ && versionRepository_->initialised && remoteLink_->branch == versionRepository_->branch;
}

void DesktopController::refreshRemoteCounts()
{
    if (remoteCountsLoading_ || !remoteTracksCurrentBranch() || !versionRepository_->head) return;
    remoteCountsLoading_ = true;
    const auto folder = folder_;
    const auto link = *remoteLink_;
    scm_.addJob([target = std::weak_ptr(completion_), folder, link] {
        auto read = version::trackingCounts(path(folder), link);
        post(target, [folder, link, result = std::move(read)](DesktopController& self) {
            self.remoteCountsLoading_ = false;
            if (self.folder_ != folder || self.remoteLink_ != link) return;
            if (const auto* counts = std::get_if<std::optional<std::pair<int, int>>>(&result)) {
                if (self.remoteCounts_ == *counts) return;
                self.remoteCounts_ = *counts;
                if (self.onChange) self.onChange();
            }
        });
    });
}

void DesktopController::syncRemote()
{
    if (!remoteLink_) { remoteStatus_ = tr("원격 연결을 먼저 설정해주세요."); changed(remoteStatus_); return; }
    if (!remoteTracksCurrentBranch()) { publishCurrentBranch(); return; }
    startPull(true, true);
}

void DesktopController::pullCurrentBranch()
{
    if (!remoteLink_) { remoteStatus_ = tr("원격 연결을 먼저 설정해주세요."); changed(remoteStatus_); return; }
    if (!remoteTracksCurrentBranch()) {
        remoteStatus_ = tr("현재 브랜치가 원격에 게시되지 않았습니다. 브랜치를 게시한 뒤 내려받아 주세요.");
        changed(remoteStatus_);
        return;
    }
    startPull(false, true);
}

void DesktopController::mergeFetchedBranch()
{
    if (!remoteTracksCurrentBranch()) {
        remoteStatus_ = tr("현재 브랜치와 연결한 원격 브랜치가 없습니다.");
        changed(remoteStatus_);
        return;
    }
    startPull(false, false);
}

void DesktopController::pushCurrentBranch()
{
    if (!remoteLink_) { remoteStatus_ = tr("원격 연결을 먼저 설정해주세요."); changed(remoteStatus_); return; }
    if (!remoteTracksCurrentBranch()) { publishCurrentBranch(); return; }
    startRemoteTransfer(RemoteOperation::push, *remoteLink_);
}

void DesktopController::publishCurrentBranch()
{
    if (!remoteLink_ || !versionRepository_ || !versionRepository_->initialised) {
        remoteStatus_ = tr("원격 연결을 먼저 설정해주세요.");
        changed(remoteStatus_);
        return;
    }
    auto link = *remoteLink_;
    link.branch = versionRepository_->branch;
    remoteFollowUp_ = RemoteFollowUp::pushAfterSave;
    startRemoteTransfer(RemoteOperation::save, link);
    if (!remoteTransferring()) remoteFollowUp_ = RemoteFollowUp::none;
}

void DesktopController::cancelRemoteTransfer()
{
    if (remoteCancelled_) {
        remoteCancelled_->store(true);
        remoteStatus_ = tr("전송 종료를 확인합니다…");
    }
}

void DesktopController::openPulledProject()
{
    if (busy() || inputActive() || playing() || !hasPulledProject()) return;
    if (!canCloseWithoutSaving()) {
        remoteStatus_ = tr("현재 편집을 저장한 뒤 받은 프로젝트를 열어주세요.");
        return;
    }

    open(pulledFolder_);
}


// Content, not edit history: after Undo or a discard the editor can hold exactly the saved project again.
bool DesktopController::editorMatchesSaved() const
{
    return pluginParameterEdits_.empty() && !automationRecording() && saved_ && saved_->source.project
        && *saved_->source.project == *snapshot().project;
}

bool DesktopController::pullMergePending() const
{
    return mergePreview_ && versionRepository_ && mergePreview_->request.right.name.starts_with("refs/remotes/ayotbi/")
        && mergePreview_->request.left.name == versionRepository_->branch && mergePreview_->request.left.commit == versionRepository_->head;
}

void DesktopController::abortPullMerge()
{
    if (!pullMergePending() || busy()) return;
    clearVersionReview();
    remoteStatus_ = tr("병합을 중단했습니다. 현재 브랜치와 작업본은 그대로입니다.");
    logGit(remoteStatus_);
    changed(remoteStatus_);
}

void DesktopController::startPull(bool push, bool fetch)
{
    if (busy() || inputActive() || playing() || editingLocked() || recoveryWriting_ || hasPendingMidiBackup()) {
        remoteStatus_ = tr("재생·입력·저장을 마친 뒤 원격 작업을 시작해주세요.");
        changed(remoteStatus_);
        return;
    }
    if (!versionRepository_ || !versionRepository_->initialised || !versionRepository_->head || !remoteLink_) return;

    clearVersionReview();
    const auto folder = folder_;
    const auto link = *remoteLink_;
    const auto repository = *versionRepository_;
    // Edits not yet saved count as changes: a pull replaces the saved project, so it must be the one at HEAD.
    const bool editorClean = editorMatchesSaved();
    const auto document = documentHash_;
    auto cancellation = std::make_shared<std::atomic_bool>(false);
    remoteCancelled_ = cancellation;
    busy_ = true;
    versionWriting_ = true;
    remoteStatus_ = !fetch ? tr("가져온 원격 브랜치를 확인합니다…") : push ? tr("동기화 · 원격에서 가져오는 중…") : tr("원격에서 가져오는 중…");
    logGit(remoteStatus_);
    changed(remoteStatus_);

    io_.addJob([target = std::weak_ptr(completion_), lifetime = cancelled_, cancellation, folder, link, repository, editorClean, document, push, fetch] {
        PullPlan plan;
        try {
            const auto cancelled = [lifetime, cancellation] { return lifetime->load() || cancellation->load(); };
            const version::RemoteTransferOptions options { cancelled, [target, cancellation](version::RemoteStage stage) {
                post(target, [stage, cancellation](DesktopController& self) {
                    if (self.remoteCancelled_ != cancellation) return;
                    self.remoteStatus_ = stageLabel(stage);
                    self.changed(self.remoteStatus_);
                });
            } };
            version::GitRepository git(path(folder));
            if (fetch) {
                const auto fetched = value(version::fetchRemoteForPull(path(folder), accessFor(link, cancelled), options));
                plan.commit = fetched.commit;
                plan.counts = fetched.incomingOutgoing;
            } else {
                plan.commit = value(git.parentHead(version::trackingReference(link)));
                plan.counts = value(version::trackingCounts(path(folder), link));
            }
            const auto current = value(git.status());
            if (!plan.counts || plan.counts->first == 0) {
                plan.kind = PullKind::upToDate;
            } else if (!editorClean || !document || current.head != repository.head || current.branch != repository.branch
                || !current.savedSourceHash || current.savedSourceHash != current.committedSourceHash) {
                plan.kind = PullKind::blocked;
            } else if (plan.counts->second == 0) {
                plan.kind = PullKind::fastForward;
                plan.project = value(git.committedModel(plan.commit));
                (void) value(git.importMedia(*plan.project, nullptr, cancelled));
            } else {
                const version::MergeRequest request { { repository.branch, *repository.head }, { version::trackingReference(link), plan.commit }, {} };
                plan.preview = value(git.previewMerge(request, cancelled));
                if (!plan.preview->result.project) {
                    plan.kind = PullKind::conflicts;
                } else {
                    plan.kind = PullKind::merge;
                    plan.candidate = value(git.prepareMerge(request, cancelled));
                    plan.project = plan.candidate->stored().project;
                    (void) value(git.importMedia(*plan.project, plan.candidate.get(), cancelled));
                }
            }
        } catch (const storage::StoreError& failure) {
            plan.error = failure;
        } catch (const std::exception& failure) {
            plan.error = setupError(link, failure);
        }

        post(target, [folder, link, push, document, repository, decided = std::move(plan)](DesktopController& self) mutable {
            self.remoteCancelled_.reset();
            const auto stop = [&self](const juce::String& message) {
                self.busy_ = false;
                self.versionWriting_ = false;
                self.remoteStatus_ = message;
                self.logGit(message);
                self.changed(message);
            };
            if (self.folder_ != folder || decided.error) {
                if (decided.candidate) self.io_.addJob([owned = std::move(decided.candidate)]() mutable { owned.reset(); });
                if (self.folder_ != folder) { self.busy_ = false; self.versionWriting_ = false; return; }
                stop(tr(decided.error->message.c_str()));
                return;
            }
            if (decided.counts) self.remoteCounts_ = decided.counts;
            const auto incoming = decided.counts ? decided.counts->first : 0;
            const auto outgoing = decided.counts ? decided.counts->second : 0;

            if (decided.kind == PullKind::upToDate) {
                stop(tr("원격에 새 커밋이 없습니다."));
                if (push && outgoing > 0) self.startRemoteTransfer(RemoteOperation::push, link);
                else self.refreshVersions();
                return;
            }
            if (decided.kind == PullKind::blocked) {
                stop(tr("원격에 새 커밋 ") + juce::String(incoming)
                    + tr("개가 있지만 커밋하지 않은 변경이 있어 내려받지 않았습니다. 커밋하거나 변경을 취소한 뒤 다시 시도하세요."));
                return;
            }
            if (decided.kind == PullKind::conflicts || (decided.kind == PullKind::merge && !self.versionAuthor_)) {
                if (decided.candidate) self.io_.addJob([owned = std::move(decided.candidate)]() mutable { owned.reset(); });
                self.mergePreview_ = std::move(decided.preview);
                const auto conflicts = self.mergePreview_->result.conflicts.size();
                self.busy_ = false;
                self.versionWriting_ = false;
                self.changedVersionReview(conflicts > 0
                    ? tr("원격 변경과 충돌 ") + juce::String(conflicts) + tr("개 · 해결할 쪽을 고른 뒤 병합 커밋을 만드세요.")
                    : tr("병합 준비 완료 · 커밋 작성자를 정하고 병합 커밋을 만드세요."));
                stop(self.versionReviewStatus_ + (push ? tr(" 병합 커밋 뒤 다시 동기화하세요.") : juce::String()));
                return;
            }

            // Open the received version first, the way a branch switch does, so a version this computer cannot play
            // (a missing plug-in, for example) never replaces the project on disk.
            auto transition = std::make_unique<PullTransition>();
            transition->candidate = std::move(decided.candidate);
            transition->advance = { repository.branch, *repository.head, document.value_or(std::string {}) };
            transition->commit = decided.commit;
            transition->push = push;
            transition->link = link;
            try {
                juce::ScopedValueSetter<bool> preparing(self.preparingRuntime_, true);
                transition->session = std::make_unique<session::ProjectSession>(std::move(*decided.project), juce::Uuid().toString().toStdString(),
                    [&self, store = self.store_](const project::ProjectSnapshot& candidate) { return self.prepareRuntime(candidate, *store); });
            } catch (const std::exception& failure) {
                if (transition->candidate) self.io_.addJob([owned = std::move(transition->candidate)]() mutable { owned.reset(); });
                stop(tr("받은 버전을 이 컴퓨터에서 열 수 없어 현재 브랜치를 유지했습니다 · ") + tr(failure.what()));
                return;
            }
            const auto author = self.versionAuthor_.value_or(version::Author {});
            self.applyPull(std::move(transition), author, "Merge remote branch '" + link.branch + "'");
        });
    });
}

void DesktopController::commitPullMerge(version::Author author, std::string message)
{
    if (busy() || editingLocked() || inputActive() || recoveryWriting_) return;
    if (playing() || hasPendingMidiBackup()) { changedVersionReview(tr("재생을 정지하고 보존 중인 MIDI 원본을 내보낸 뒤 병합해주세요.")); return; }
    if (!pullMergePending() || !mergePreview_->result.project) { changedVersionReview(tr("충돌을 모두 해결한 뒤 병합 커밋을 만들어주세요.")); return; }
    if (!editorMatchesSaved() || !documentHash_) { changedVersionReview(tr("저장하지 않은 편집이 있습니다. 저장하거나 되돌린 뒤 병합해주세요.")); return; }

    const auto folder = folder_;
    const auto request = mergePreview_->request;
    const version::BranchAdvance advance { request.left.name, request.left.commit, *documentHash_ };
    busy_ = true;
    versionWriting_ = true;
    changedVersionReview(tr("병합 결과에 필요한 음원과 플러그인 상태를 준비합니다…"));

    io_.addJob([target = std::weak_ptr(completion_), lifetime = cancelled_, folder, request, advance, commitAuthor = std::move(author), commitMessage = std::move(message)] {
        std::shared_ptr<const version::MergeCandidate> candidate;
        std::optional<storage::StoreError> error;
        try {
            version::GitRepository git(path(folder));
            candidate = value(git.prepareMerge(request, [lifetime] { return lifetime->load(); }));
            (void) value(git.importMedia(candidate->stored().project, candidate.get(), [lifetime] { return lifetime->load(); }));
        } catch (const storage::StoreError& failure) { error = failure; }
        catch (const std::exception& failure) { error = storage::StoreError { "pull_merge", failure.what(), {} }; }

        post(target, [folder, advance, commitAuthor, commitMessage, prepared = std::move(candidate), error](DesktopController& self) mutable {
            const auto fail = [&self](const juce::String& text) {
                self.busy_ = false;
                self.versionWriting_ = false;
                self.changedVersionReview(text);
            };
            if (self.folder_ != folder) { self.busy_ = false; self.versionWriting_ = false; return; }
            if (error) { fail(tr(error->message.c_str())); return; }

            auto transition = std::make_unique<PullTransition>();
            transition->advance = advance;
            transition->commit = {};
            transition->link = self.remoteLink_.value_or(version::RemoteLink {});
            try {
                juce::ScopedValueSetter<bool> preparing(self.preparingRuntime_, true);
                transition->session = std::make_unique<session::ProjectSession>(prepared->stored().project, juce::Uuid().toString().toStdString(),
                    [&self, store = self.store_](const project::ProjectSnapshot& source) { return self.prepareRuntime(source, *store); });
            } catch (const std::exception& failure) {
                self.io_.addJob([owned = std::move(prepared)]() mutable { owned.reset(); });
                fail(tr("병합 결과를 이 컴퓨터에서 열 수 없어 현재 브랜치를 유지했습니다 · ") + tr(failure.what()));
                return;
            }
            transition->candidate = std::move(prepared);
            self.applyPull(std::move(transition), commitAuthor, commitMessage);
        });
    });
}

// Moves the branch and the saved project to the received version, then, for a sync, pushes the result.
// Expects busy_ and versionWriting_ to be set; clears them when done.
void DesktopController::applyPull(std::unique_ptr<PullTransition> transition, version::Author author, std::string message)
{
    pullTransition_ = std::move(transition);
    const auto folder = folder_;
    const auto advance = pullTransition_->advance;
    const auto candidate = pullTransition_->candidate;
    const auto commit = pullTransition_->commit;
    const auto push = pullTransition_->push;
    const auto link = pullTransition_->link;
    remoteStatus_ = candidate ? tr("병합 커밋을 기록하고 작업본을 바꿉니다…") : tr("받은 버전으로 브랜치를 옮깁니다…");
    changed(remoteStatus_);

    io_.addJob([target = std::weak_ptr(completion_), lifetime = cancelled_, folder, advance, candidate, commit, push, link,
        commitAuthor = std::move(author), commitMessage = std::move(message)] {
        PullApplied applied;
        try {
            version::GitRepository git(path(folder));
            applied.commit = value(candidate ? git.mergeIntoBranch(advance, *candidate, commitAuthor, commitMessage) : git.fastForward(advance, commit));
            applied.stored = value(storage::ProjectStore(path(folder)).load());
            if (push) {
                const auto cancelled = [lifetime] { return lifetime->load(); };
                const auto pushed = version::pushRemote(path(folder), accessFor(link, cancelled), { cancelled, {} });
                if (const auto* failure = std::get_if<storage::StoreError>(&pushed)) applied.pushError = *failure;
            }
        } catch (const storage::StoreError& failure) {
            (applied.commit ? applied.pushError : applied.error) = failure;
        } catch (const std::exception& failure) {
            (applied.commit ? applied.pushError : applied.error) = setupError(link, failure);
        }

        post(target, [folder, push, merged = candidate != nullptr, outcome = std::move(applied)](DesktopController& self) mutable {
            auto finished = std::exchange(self.pullTransition_, nullptr);
            if (finished && finished->candidate) self.io_.addJob([owned = std::move(finished->candidate)]() mutable { owned.reset(); });
            self.busy_ = false;
            self.versionWriting_ = false;
            if (self.folder_ != folder) return;
            if (outcome.error || !outcome.commit || !outcome.stored) {
                self.remoteStatus_ = tr(outcome.error ? outcome.error->message.c_str() : "내려받기를 마치지 못했습니다.");
                self.logGit(self.remoteStatus_);
                if (merged) self.changedVersionReview(self.remoteStatus_);
                else self.changed(self.remoteStatus_);
                return;
            }

            const auto& stored = *outcome.stored;
            if (finished && finished->session && *finished->session->editor().snapshot().project == stored.project)
                self.activateProject(std::move(finished->session), self.store_, self.folder_, stored.documentHash);
            else
                self.open(self.folder_);
            auto status = (merged ? tr("병합 커밋으로 내려받았습니다 · ") : tr("빨리 감기로 내려받았습니다 · "))
                + juce::String(outcome.commit->commit.substr(0, 12));
            if (!outcome.commit->notice.empty()) status += " · " + tr(outcome.commit->notice.c_str());
            if (push) status += outcome.pushError ? tr("\n밀어넣기 실패 · ") + tr(outcome.pushError->message.c_str()) : tr(" · 밀어넣기 완료");
            self.remoteStatus_ = status;
            self.logGit(status);
            self.changed(status);
            self.refreshVersions();
            self.refreshRecoveries();
        });
    });
}

}
