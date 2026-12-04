#include "DesktopController.h"
#include "SamplePreview.h"
#include "project/ClipConsolidation.h"
#include "project/TrackBounce.h"
#include "render/RenderJob.h"
#include "storage/JuceFilePath.h"

#include <juce_cryptography/juce_cryptography.h>

namespace ayotbi::desktop {
namespace {

storage::StoreResult<std::string> renderGeneratedAudio(const project::Project& model, const project::RenderSettings& settings,
    const engine::PluginRegistry& plugins, storage::ProjectStore& destination, const std::function<bool()>& cancelled,
    std::atomic<float>& progress)
{
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("ayotbi-generated-audio-" + juce::Uuid().toString());
    if (const auto result = folder.createDirectory(); result.failed())
        return storage::StoreError { "generated_audio_io", result.getErrorMessage().toStdString(), {} };

    struct ScratchFolder {
        juce::File folder;
        ~ScratchFolder() { folder.deleteRecursively(); }
    } scratch { folder };

    const auto projectFolder = folder.getChildFile("source");
    storage::ProjectStore source(storage::filePath(projectFolder));
    const auto copyContent = [&](storage::ContentKind kind, const std::string& hash) -> std::optional<storage::StoreError> {
        const auto copied = source.importContent(kind, destination.contentPath(kind, hash), cancelled);
        if (const auto* error = std::get_if<storage::StoreError>(&copied)) return *error;
        if (std::get<std::string>(copied) != hash)
            return storage::StoreError { "generated_audio_source", "렌더 원본의 해시가 일치하지 않습니다.", {} };

        return {};
    };
    for (const auto& [hash, asset] : model.assets) {
        (void)asset;
        if (auto error = copyContent(storage::ContentKind::audio, hash)) return std::move(*error);
    }
    for (const auto& [id, plugin] : model.plugins) {
        (void)id;
        if (plugin.stateHash) {
            if (auto error = copyContent(storage::ContentKind::pluginState, *plugin.stateHash)) return std::move(*error);
        }
    }

    const project::ProjectSnapshot snapshot { std::make_shared<const project::Project>(model), "generated-audio", 0 };
    const auto saved = source.save(snapshot, {});
    if (const auto* error = std::get_if<storage::StoreError>(&saved)) return *error;

    const auto rendered = render::exportProject(projectFolder, std::get<storage::SaveResult>(saved).documentHash,
        plugins, settings, folder, cancelled, progress);
    if (const auto* error = std::get_if<storage::StoreError>(&rendered)) return *error;

    const auto& verified = std::get<render::VerifiedRender>(rendered);
    const auto imported = destination.importContent(storage::ContentKind::audio,
        storage::filePath(verified.folder.getChildFile("mix.wav")), cancelled);
    if (const auto* error = std::get_if<storage::StoreError>(&imported)) return *error;
    if (std::get<std::string>(imported) != verified.listeningHash)
        return storage::StoreError { "generated_audio_result", "생성한 WAV의 해시를 검증할 수 없습니다.", {} };

    return verified.listeningHash;
}

}

void DesktopController::consolidateClips(const std::set<project::Id>& selected, std::function<void(project::Id)> onComplete)
{
    if (busy() || inputActive() || automationRecording() || editingLocked()) return;

    const auto source = snapshot();
    auto plan = project::planClipConsolidation(*source.project, selected,
        [] { return juce::Uuid().toString().toStdString(); });
    if (auto* issues = std::get_if<project::ValidationIssues>(&plan)) {
        applyClipCommands(std::move(*issues), source);
        return;
    }
    if (auto* midi = std::get_if<project::MidiConsolidation>(&plan)) {
        if (applyClipCommands(std::move(midi->edit), source)) {
            if (onComplete) onComplete(midi->resultClip);
            changed(juce::String::fromUTF8("MIDI 클립 통합 완료 · Undo 한 번으로 복원"));
        }
        return;
    }

    stop();
    rendering_ = true;
    renderCancelled_->store(false);
    renderProgress_->store(0.0f);
    renderStatus_ = juce::String::fromUTF8("오디오 클립 통합 렌더 중…");
    changed(renderStatus_);
    io_.addJob([target = std::weak_ptr(completion_), plan = std::get<project::AudioConsolidation>(std::move(plan)),
        source, store = store_, cancellation = renderCancelled_, lifetime = cancelled_, progress = renderProgress_,
        onComplete = std::move(onComplete)]() mutable {
        const auto cancelled = [cancellation, lifetime] { return cancellation->load() || lifetime->load(); };
        auto result = [&]() -> storage::StoreResult<std::string> {
            try { return renderGeneratedAudio(plan.renderProject, plan.renderPlan.settings, {}, *store, cancelled, *progress); }
            catch (const std::exception& error) { return storage::StoreError { "consolidation_io", error.what(), {} }; }
        }();
        post(target, [plan = std::move(plan), source, result = std::move(result), cancellation, onComplete = std::move(onComplete)]
            (DesktopController& self) mutable {
            self.rendering_ = false;
            if (cancellation->load()) {
                self.renderStatus_ = juce::String::fromUTF8("오디오 클립 통합을 취소했습니다.");
                self.changed(self.renderStatus_);
                return;
            }
            if (const auto* error = std::get_if<storage::StoreError>(&result)) {
                self.renderStatus_ = juce::String::fromUTF8(error->message.c_str());
                self.changed(self.renderStatus_);
                return;
            }

            auto edit = project::finishAudioConsolidation(*source.project, plan, std::get<std::string>(result));
            if (!self.applyClipCommands(std::move(edit), source)) {
                self.renderStatus_ = self.status_;
                return;
            }

            if (onComplete) onComplete(plan.resultClip);
            self.renderStatus_ = juce::String::fromUTF8("오디오 클립 통합 완료 · Undo 한 번으로 복원");
            self.changed(self.renderStatus_);
        });
    });
}

void DesktopController::bounceTracks(std::vector<project::Id> tracks, bool group, std::function<void(project::Id)> onComplete)
{
    renderTrackAudio(std::move(tracks), group ? TrackRenderAction::folderBounce : TrackRenderAction::bounce, std::move(onComplete));
}

void DesktopController::setTrackFrozen(const project::Id& id, bool frozen)
{
    if (busy() || inputActive() || automationRecording() || editingLocked()) return;

    const auto current = snapshot();
    const auto track = current.project->tracks.find(id);
    if (track == current.project->tracks.end() || track->second.frozen.has_value() == frozen) return;

    if (frozen) {
        renderTrackAudio({ id }, TrackRenderAction::freeze);
        return;
    }

    auto editable = track->second;
    editable.frozen.reset();
    if (execute(project::Apply { { project::Put<project::Track> { id, std::move(editable), project::PutMode::replace } } }))
        changed(juce::String::fromUTF8("트랙 고정 해제 · 원본 클립과 장치 복원"));
}

void DesktopController::renderTrackAudio(std::vector<project::Id> tracks, TrackRenderAction action, std::function<void(project::Id)> onComplete)
{
    if (busy() || inputActive() || automationRecording() || editingLocked()) return;
    if (!applyPluginParameterEdits()) return;

    const auto source = snapshot();
    std::vector<project::Id> targets;
    for (const auto& id : tracks) {
        const auto prepared = project::planPreFaderRender(*source.project, id);
        if (const auto* issues = std::get_if<project::ValidationIssues>(&prepared)) {
            const auto& issue = issues->front();
            if (action == TrackRenderAction::folderBounce && (issue.code == "bounce_empty" || issue.code == "bounce_track")) continue;

            changed(juce::String::fromUTF8(issue.message.c_str()));
            return;
        }
        if (source.project->tracks.at(id).kind == project::TrackKind::midi && !hasTrackInstrument(id, source)) {
            changed(juce::String::fromUTF8("MIDI 트랙을 바운스하려면 악기를 연결해주세요."));
            return;
        }

        targets.push_back(id);
    }
    if (targets.empty()) {
        changed(juce::String::fromUTF8("바운스할 편곡 트랙이 없습니다."));
        return;
    }

    stop();
    auto captured = storage::captureProjectSnapshot(session_->editor(), runtime().pluginSnapshots());
    if (const auto* error = std::get_if<storage::StoreError>(&captured)) {
        changed(juce::String::fromUTF8(error->message.c_str()));
        return;
    }

    rendering_ = true;
    renderCancelled_->store(false);
    renderProgress_->store(0.0f);
    const bool freeze = action == TrackRenderAction::freeze;
    renderStatus_ = juce::String::fromUTF8(freeze ? "트랙 고정 렌더 중…" : "트랙 바운스 렌더 중…");
    changed(renderStatus_);
    io_.addJob([target = std::weak_ptr(completion_), targets = std::move(targets), source, store = store_,
        captured = std::get<storage::CapturedProjectSnapshot>(std::move(captured)), registry = plugins_,
        cancellation = renderCancelled_, lifetime = cancelled_, progress = renderProgress_,
        freeze, onComplete = std::move(onComplete)]() mutable {
        const auto cancelled = [cancellation, lifetime] { return cancellation->load() || lifetime->load(); };
        using RenderedTracks = std::pair<project::ProjectSnapshot, std::vector<project::RenderedTrack>>;
        auto result = [&]() -> storage::StoreResult<RenderedTracks> {
            try {
                auto snapshot = storage::materialiseProjectSnapshot(captured, source, *store);
                if (const auto* error = std::get_if<storage::StoreError>(&snapshot)) return *error;

                auto renderedSource = std::get<project::ProjectSnapshot>(std::move(snapshot));
                std::vector<project::RenderedTrack> outputs;
                for (const auto& id : targets) {
                    auto job = project::planPreFaderRender(*renderedSource.project, id);
                    if (const auto* issues = std::get_if<project::ValidationIssues>(&job))
                        return storage::StoreError { issues->front().code, issues->front().message, {} };

                    auto prepared = std::get<project::PreFaderRender>(std::move(job));
                    std::atomic<float> itemProgress { 0.0f };
                    auto rendered = renderGeneratedAudio(prepared.project, prepared.plan.settings, registry, *store, cancelled,
                        targets.size() == 1 ? *progress : itemProgress);
                    if (const auto* error = std::get_if<storage::StoreError>(&rendered)) return *error;

                    const auto& plan = prepared.plan;
                    outputs.push_back({ id, juce::Uuid().toString().toStdString(), std::get<std::string>(std::move(rendered)),
                        { plan.settings.sampleRateHz, plan.settings.channels, { plan.frames } }, prepared.position });
                    progress->store(static_cast<float>(outputs.size()) / static_cast<float>(targets.size()));
                }

                return RenderedTracks { std::move(renderedSource), std::move(outputs) };
            } catch (const std::exception& error) {
                return storage::StoreError { "bounce_render", error.what(), {} };
            }
        }();
        post(target, [source, result = std::move(result), cancellation, freeze, onComplete = std::move(onComplete)](DesktopController& self) {
            self.rendering_ = false;
            if (cancellation->load()) {
                self.renderStatus_ = juce::String::fromUTF8(freeze ? "트랙 고정을 취소했습니다." : "트랙 바운스를 취소했습니다.");
                self.changed(self.renderStatus_);
                return;
            }
            if (const auto* error = std::get_if<storage::StoreError>(&result)) {
                self.renderStatus_ = juce::String::fromUTF8(error->message.c_str());
                self.changed(self.renderStatus_);
                return;
            }

            if (!self.applyPluginParameterEdits()) return;

            const auto& [rendered, outputs] = std::get<RenderedTracks>(result);
            auto edit = freeze ? project::applyTrackFreeze(*source.project, *rendered.project, outputs.front())
                : project::applyTrackBounce(*source.project, *rendered.project, outputs);
            if (!self.applyClipCommands(std::move(edit), source)) {
                self.renderStatus_ = self.status_;
                return;
            }

            if (onComplete) onComplete(outputs.front().clip);

            self.renderStatus_ = juce::String::fromUTF8(freeze ? "트랙 고정 완료" : "트랙 바운스 완료 · Undo 한 번으로 복원");
            self.changed(self.renderStatus_);
        });
    });
}

void DesktopController::stopPreview()
{
    previewRequest_.reset();
    if (previewCancel_) previewCancel_->store(true);
    previewCancel_.reset();
    if (previewReader_) {
        previewTransport_.stop();
        engine_->getDeviceManager().deviceManager.removeAudioCallback(&previewPlayer_);
        previewPlayer_.setSource(nullptr);
        previewTransport_.setSource(nullptr);
        previewReader_.reset();
    }
    previewFile_.reset();
}

void DesktopController::startPreview(std::unique_ptr<juce::AudioFormatReader> reader, juce::String status,
    std::shared_ptr<juce::TemporaryFile> file)
{
    if (!ensureAudioOutput()) {
        reader.reset();
        return;
    }

    const auto rate = reader->sampleRate;
    if (!previewThread_.isThreadRunning()) previewThread_.startThread();
    previewFile_ = std::move(file);
    previewReader_ = std::make_unique<juce::AudioFormatReaderSource>(reader.release(), true);
    previewTransport_.setSource(previewReader_.get(), 32768, &previewThread_, rate);
    previewPlayer_.setSource(&previewTransport_);
    engine_->getDeviceManager().deviceManager.addAudioCallback(&previewPlayer_);
    previewTransport_.start();
    changed(std::move(status));
}

void DesktopController::previewAudio(const juce::File& file, std::optional<std::string> expectedHash, std::optional<AudioPreviewRange> range)
{
    if (busy() || inputActive() || editingLocked() || playing()) {
        changed(juce::String::fromUTF8("재생과 입력을 멈춘 뒤 미리 들어주세요."));
        return;
    }

    stopPreview();
    const auto request = juce::Uuid().toString().toStdString();
    previewRequest_ = request;
    io_.addJob([target = std::weak_ptr(completion_), file, request, expectedHash, range] {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        auto result = std::make_shared<std::unique_ptr<juce::AudioFormatReader>>();
        try {
            if (!expectedHash) {
                result->reset(formats.createReaderFor(file));
            } else if (auto input = file.createInputStream();
                input && juce::SHA256(*input).toHexString().toStdString() == *expectedHash && input->setPosition(0)) {
                result->reset(formats.createReaderFor(std::move(input)));
            }
            if (*result && range) {
                const auto offset = range->offset.value;
                const auto length = range->length.value;
                if (offset >= 0 && length > 0 && offset <= (*result)->lengthInSamples && length <= (*result)->lengthInSamples - offset) {
                    auto source = std::move(*result);
                    auto subsection = std::make_unique<juce::AudioSubsectionReader>(source.get(), offset, length, true);
                    source.release();
                    *result = std::move(subsection);
                } else {
                    result->reset();
                }
            }
        } catch (const std::exception&) {
            result->reset();
        }

        post(target, [request, result](DesktopController& self) {
            if (self.previewRequest_ != request) return;

            self.previewRequest_.reset();
            if (self.inputActive() || self.playing() || self.busy()) return;
            if (!*result) {
                self.changed(juce::String::fromUTF8("미리 들을 오디오 파일을 읽지 못했습니다."));
                return;
            }
            self.startPreview(std::move(*result), juce::String::fromUTF8("미리 듣기 재생 중"));
        });
    });
}

void DesktopController::previewMatchedSample(const juce::File& file, const SampleMetadata& sample)
{
    if (busy() || inputActive() || editingLocked() || playing()) {
        changed(juce::String::fromUTF8("재생과 입력을 멈춘 뒤 미리 들어주세요."));
        return;
    }

    const auto source = snapshot();
    const auto transform = samplePreviewTransform(sample, *source.project, positionSeconds());
    if (!transform.active()) {
        previewAudio(file);
        return;
    }

    stopPreview();
    const auto request = juce::Uuid().toString().toStdString();
    previewRequest_ = request;
    previewCancel_ = std::make_shared<std::atomic_bool>(false);
    changed(juce::String::fromUTF8("곡에 맞춘 미리 듣기 준비 중…"));
    io_.addJob([target = std::weak_ptr(completion_), file, transform, source, request, cancellation = previewCancel_] {
        struct PreparedPreview {
            std::shared_ptr<juce::TemporaryFile> file;
            std::unique_ptr<juce::AudioFormatReader> reader;
            juce::String error;
        };
        auto preview = std::make_shared<PreparedPreview>();
        try {
            auto prepared = prepareSamplePreview(file, transform, [cancellation] { return cancellation->load(); });
            if (const auto* error = std::get_if<storage::StoreError>(&prepared)) {
                preview->error = juce::String::fromUTF8(error->message.c_str());
            } else {
                preview->file = std::get<std::shared_ptr<juce::TemporaryFile>>(std::move(prepared));
                juce::WavAudioFormat wav;
                auto input = preview->file->getFile().createInputStream();
                if (input) preview->reader.reset(wav.createReaderFor(input.release(), true));
                if (!preview->reader) preview->error = juce::String::fromUTF8("변환한 미리 듣기 WAV를 읽을 수 없습니다.");
            }
        } catch (const std::exception& error) {
            preview->error = juce::String::fromUTF8(error.what());
        }

        post(target, [request, source, transform, preview](DesktopController& self) {
            if (self.previewRequest_ != request) return;

            self.previewRequest_.reset();
            self.previewCancel_.reset();
            const auto current = self.snapshot();
            if (current.generation != source.generation || current.revision != source.revision) {
                self.changed(juce::String::fromUTF8("곡이 바뀌었습니다. 미리 듣기를 다시 실행해주세요."));
                return;
            }
            if (self.inputActive() || self.playing() || self.busy()) return;
            if (!preview->reader) {
                self.changed(preview->error);
                return;
            }

            auto label = juce::String::fromUTF8("곡에 맞춰 미리 듣는 중");
            if (transform.sourceBpm) label += juce::String::fromUTF8(" · ") + juce::String(transform.projectBpm) + " BPM";
            if (transform.transpose != 0)
                label += juce::String::fromUTF8(" · ") + juce::String(transform.transpose) + juce::String::fromUTF8(" 반음");
            self.startPreview(std::move(preview->reader), std::move(label), std::move(preview->file));
        });
    });
}

void DesktopController::previewRender(const juce::File& folder)
{
    if (busy() || inputActive() || editingLocked() || playing()) return;

    stopPreview();
    const auto request = juce::Uuid().toString().toStdString();
    previewRequest_ = request;
    io_.addJob([target = std::weak_ptr(completion_), folder, request, lifetime = cancelled_] {
        storage::StoreResult<render::VerifiedRender> result;
        try {
            result = render::verifyPackage(folder, [lifetime] { return lifetime->load(); });
        } catch (const std::exception& error) {
            result = storage::StoreError { "render_package", error.what(), {} };
        }

        post(target, [result = std::move(result), request](DesktopController& self) {
            if (self.previewRequest_ != request) return;

            self.previewRequest_.reset();
            if (const auto* error = std::get_if<storage::StoreError>(&result)) {
                self.changed(error->message);
                return;
            }

            const auto& verified = std::get<render::VerifiedRender>(result);
            self.previewAudio(verified.listeningFile(), verified.listeningHash);
        });
    });
}

void DesktopController::saveAndExportAudio(project::RenderSettings settings, juce::File parent)
{
    if (!dirty() && documentHash_) {
        exportAudio(settings, parent);
        return;
    }

    requestSave([this, settings = std::move(settings), parent = std::move(parent)](const storage::SavedProjectSnapshot& saved) {
        if (!saved.matches(snapshot()) || dirty()) {
            renderStatus_ = juce::String::fromUTF8("저장 중 새 편집이 생겼습니다. 내보내기를 다시 실행해주세요.");
            changed(renderStatus_);
            return;
        }

        exportAudio(settings, parent);
    });
}

void DesktopController::exportAudio(const project::RenderSettings& settings, const juce::File& parent)
{
    if (busy() || inputActive() || recoveryWriting_ || editingLocked()) return;
    if (dirty() || !documentHash_) { renderStatus_ = juce::String::fromUTF8("먼저 프로젝트를 저장해주세요. 저장한 플러그인 상태를 렌더합니다."); changed(renderStatus_); return; }
    stop(); rendering_ = true; renderCancelled_->store(false); renderProgress_->store(0);
    renderStatus_ = juce::String::fromUTF8("오디오 렌더 중 · 취소할 수 있습니다."); changed(renderStatus_);
    io_.addJob([target = std::weak_ptr(completion_), folder = folder_, hash = *documentHash_, registry = plugins_, settings, parent,
        cancellation = renderCancelled_, lifetime = cancelled_, progress = renderProgress_] {
        auto result = render::exportProject(folder, hash, registry, settings, parent,
            [cancellation, lifetime] { return cancellation->load() || lifetime->load(); }, *progress);
        post(target, [result = std::move(result)](DesktopController& self) {
            self.rendering_ = false;
            if (const auto* error = std::get_if<storage::StoreError>(&result)) self.renderStatus_ = juce::String::fromUTF8(error->message.c_str());
            else {
                self.lastRenderFolder_ = std::get<render::VerifiedRender>(result).folder;
                self.renderStatus_ = juce::String::fromUTF8("렌더 검증·저장 완료 · ") + self.lastRenderFolder_.getFullPathName();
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

juce::File DesktopController::listeningMixFile() const
{
    if (!renderedPlayback_ || renderedPlayback_->assets.empty()) return {};
    return audioFile(renderedPlayback_->assets.begin()->first);
}

void DesktopController::openRenderedProject(const juce::File& folder)
{
    if (busy() || inputActive() || recoveryWriting_ || hasPendingMidiBackup()) return;
    if (!canCloseWithoutSaving()) { changed(juce::String::fromUTF8("현재 편집을 저장한 뒤 렌더 패키지를 열어주세요.")); return; }
    busy_ = true; const auto dispatch = snapshot();
    changed(juce::String::fromUTF8("렌더 원본과 오디오 해시·포맷을 확인합니다…"));
    io_.addJob([target = std::weak_ptr(completion_), folder, dispatch, lifetime = cancelled_] {
        storage::StoreResult<render::VerifiedRender> result;
        try { result = render::verifyPackage(folder, [lifetime] { return lifetime->load(); }); }
        catch (const std::exception& error) { result = storage::StoreError { "render_package", error.what(), {} }; }
        auto cache = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("Ayotbi/render-playback").getChildFile(juce::Uuid().toString());
        auto store = std::make_shared<storage::ProjectStore>(std::filesystem::u8path(cache.getFullPathName().toStdString()));
        std::string playbackHash;
        if (const auto* verified = std::get_if<render::VerifiedRender>(&result)) {
            auto imported = render::importForListening(*verified, *store, [lifetime] { return lifetime->load(); });
            if (const auto* error = std::get_if<storage::StoreError>(&imported)) result = *error;
            else playbackHash = std::get<std::string>(std::move(imported));
        }
        post(target, [result = std::move(result), store, cache, dispatch, playbackHash = std::move(playbackHash)](DesktopController& self) {
            self.busy_ = false;
            if (self.preparingRuntime_) { cache.deleteRecursively(); self.changed(juce::String::fromUTF8("현재 실행 후보를 준비 중이어서 렌더 청취 열기를 취소했습니다.")); return; }
            if (const auto* error = std::get_if<storage::StoreError>(&result)) { cache.deleteRecursively(); self.changed(error->message); return; }
            if (self.snapshot().generation != dispatch.generation || self.snapshot().revision != dispatch.revision) {
                cache.deleteRecursively(); self.changed(juce::String::fromUTF8("열기 중 편집이 바뀌어 렌더 청취를 취소했습니다.")); return;
            }
            const auto& verified = std::get<render::VerifiedRender>(result);
            juce::ScopedValueSetter<bool> preparing(self.preparingRuntime_, true);
            const auto playback = render::playbackModel(verified, playbackHash);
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
