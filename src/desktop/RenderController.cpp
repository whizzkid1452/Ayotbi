#include "DesktopController.h"
#include "render/RenderJob.h"

namespace ayotbi::desktop {

void DesktopController::saveAndExportWav(project::RenderSettings settings, juce::File parent)
{
    if (!dirty() && documentHash_) {
        exportWav(settings, parent);
        return;
    }

    save([this, settings = std::move(settings), parent = std::move(parent)](const storage::SavedProjectSnapshot& saved) {
        if (!saved.matches(snapshot()) || dirty()) {
            renderStatus_ = juce::String::fromUTF8("저장 중 새 편집이 생겼습니다. 내보내기를 다시 실행해주세요.");
            changed(renderStatus_);
            return;
        }

        exportWav(settings, parent);
    });
}

void DesktopController::exportWav(const project::RenderSettings& settings, const juce::File& parent)
{
    if (busy() || inputActive() || recoveryWriting_ || editingLocked()) return;
    if (dirty() || !documentHash_) { renderStatus_ = juce::String::fromUTF8("먼저 프로젝트를 저장해주세요. 저장한 플러그인 상태를 렌더합니다."); changed(renderStatus_); return; }
    stop(); rendering_ = true; renderCancelled_->store(false); renderProgress_->store(0);
    renderStatus_ = juce::String::fromUTF8("WAV 렌더 중 · 취소할 수 있습니다."); changed(renderStatus_);
    io_.addJob([target = std::weak_ptr(completion_), folder = folder_, hash = *documentHash_, registry = plugins_, settings, parent,
        cancellation = renderCancelled_, lifetime = cancelled_, progress = renderProgress_] {
        auto result = render::exportProject(folder, hash, registry, settings, parent,
            [cancellation, lifetime] { return cancellation->load() || lifetime->load(); }, *progress);
        post(target, [result = std::move(result)](DesktopController& self) {
            self.rendering_ = false;
            if (const auto* error = std::get_if<storage::StoreError>(&result)) self.renderStatus_ = juce::String::fromUTF8(error->message.c_str());
            else {
                self.lastRenderFolder_ = std::get<render::VerifiedRender>(result).folder;
                self.renderStatus_ = juce::String::fromUTF8("WAV 검증·저장 완료: ") + self.lastRenderFolder_.getFullPathName();
            }
            self.changed(self.renderStatus_);
        });
    });
}

void DesktopController::cancelRender()
{
    if (!rendering_) return;
    renderCancelled_->store(true); renderStatus_ = juce::String::fromUTF8("렌더 도구 종료를 기다립니다…"); changed(renderStatus_);
}

void DesktopController::openRenderedProject(const juce::File& folder)
{
    if (busy() || inputActive() || recoveryWriting_ || hasPendingMidiBackup()) return;
    if (!canCloseWithoutSaving()) { changed(juce::String::fromUTF8("현재 편집을 저장한 뒤 렌더 패키지를 열어주세요.")); return; }
    busy_ = true; const auto dispatch = snapshot();
    changed(juce::String::fromUTF8("렌더 원본·WAV 해시와 포맷을 확인합니다…"));
    io_.addJob([target = std::weak_ptr(completion_), folder, dispatch, lifetime = cancelled_] {
        storage::StoreResult<render::VerifiedRender> result;
        try { result = render::verifyPackage(folder, [lifetime] { return lifetime->load(); }); }
        catch (const std::exception& error) { result = storage::StoreError { "render_package", error.what(), {} }; }
        auto cache = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("Ayotbi/render-playback").getChildFile(juce::Uuid().toString());
        auto store = std::make_shared<storage::ProjectStore>(std::filesystem::u8path(cache.getFullPathName().toStdString()));
        if (const auto* verified = std::get_if<render::VerifiedRender>(&result)) {
            const auto imported = store->importContent(storage::ContentKind::audio,
                std::filesystem::u8path(folder.getChildFile("mix.wav").getFullPathName().toStdString()), [lifetime] { return lifetime->load(); });
            if (const auto* error = std::get_if<storage::StoreError>(&imported)) result = *error;
            else if (std::get<std::string>(imported) != verified->mixHash) result = storage::StoreError { "render_changed", "검증 후 렌더 파일이 변경되었습니다.", {} };
        }
        post(target, [result = std::move(result), store, cache, dispatch](DesktopController& self) {
            self.busy_ = false;
            if (self.preparingRuntime_) { cache.deleteRecursively(); self.changed(juce::String::fromUTF8("현재 실행 후보를 준비 중이어서 렌더 청취 열기를 취소했습니다.")); return; }
            if (const auto* error = std::get_if<storage::StoreError>(&result)) { cache.deleteRecursively(); self.changed(error->message); return; }
            if (self.snapshot().generation != dispatch.generation || self.snapshot().revision != dispatch.revision) {
                cache.deleteRecursively(); self.changed(juce::String::fromUTF8("열기 중 편집이 바뀌어 렌더 청취를 취소했습니다.")); return;
            }
            const auto& verified = std::get<render::VerifiedRender>(result);
            juce::ScopedValueSetter<bool> preparing(self.preparingRuntime_, true);
            const auto playback = render::playbackModel(verified);
            try {
                auto candidate = std::make_unique<session::ProjectSession>(verified.source, juce::Uuid().toString().toStdString(),
                    [&self, store, playback](const project::ProjectSnapshot& source) { return self.prepareRuntime(source, *store, playback); });
                self.stop(); self.session_ = std::move(candidate); self.store_ = store; self.renderedPlayback_ = playback;
                self.folder_ = verified.folder; self.renderListening_ = true;
                self.versionRepository_.reset(); self.versionHistory_.clear(); self.versionStatus_ = juce::String::fromUTF8("렌더 청취는 읽기 전용입니다.");
                self.clearVersionReview();
                self.saved_ = storage::SavedProjectSnapshot { verified.sourceHash, self.snapshot() }; self.documentHash_.reset(); self.pristine_ = true;
                self.recoveries_ = {}; self.recoveryIdentity_.reset();
                self.recoveryStatus_ = juce::String::fromUTF8("렌더 청취 전용 · 원본 편집·플러그인·자동 저장 비활성화");
                self.renderStatus_ = juce::String::fromUTF8("검증한 렌더 청취 · 원본 ") + juce::String(verified.plan.settings.beginSeconds, 3)
                    + " ~ " + juce::String(verified.plan.settings.endSeconds, 3) + juce::String::fromUTF8("초 · 청취 위치 0초부터");
                self.changed(self.renderStatus_);
            } catch (const std::exception& error) {
                cache.deleteRecursively(); self.changed(juce::String::fromUTF8(error.what()));
            }
        });
    });
}

}
