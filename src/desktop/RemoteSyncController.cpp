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
            if (const auto* error = std::get_if<storage::StoreError>(&completed)) {
                self.remoteStatus_ = tr(error->message.c_str());
            } else {
                self.remoteLink_ = std::get<std::optional<version::RemoteLink>>(completed);
                ++self.remoteLinkRevision_;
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
                if (!version::validRemoteOrigin(settings.origin)) throw collaboration::AccountError("invalid_origin");
                const auto cancelled = [lifetime, cancellation] { return lifetime->load() || cancellation->load(); };
                const auto token = settings.githubRepository.empty()
                    ? collaboration::readCredential(juce::String(settings.origin)).toStdString() : githubCredential(cancelled);
                const version::RemoteAccess access { settings, token };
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
                    : operation == RemoteOperation::fetch ? version::fetchRemote(path(folder), access, options)
                    : version::pullRemote(path(destination), access, options);
                if (const auto* failure = std::get_if<storage::StoreError>(&transfer))
                    error = *failure;
                else
                    result = std::get<version::RemoteVersion>(std::move(transfer));
            }
        } catch (const collaboration::AccountError& failure) {
            error = std::string_view(failure.what()) == "invalid_origin"
                ? storage::StoreError { "remote_settings", "HTTPS 협업 서버 주소를 확인해주세요.", {} }
                : storage::StoreError { "remote_auth", "협업 계정과 운영체제 자격 증명 저장소를 확인해주세요.", {} };
        } catch (const std::exception&) {
            error = storage::StoreError { "remote_operation", settings.githubRepository.empty()
                ? "원격 작업을 준비하지 못했습니다." : "GitHub CLI 설치와 gh auth login 상태를 확인해주세요.", {} };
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

            self.changed(self.remoteStatus_);
            if (!error && operation == RemoteOperation::fetch) self.refreshVersions();
        });
    });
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

}
