#include "DesktopController.h"
#include "storage/FileIO.h"
#include "storage/JuceFilePath.h"

namespace ayotbi::desktop {
namespace {
storage::SnapshotIdentity identity(const project::ProjectSnapshot& source) { return { source.project->id, source.generation, source.revision }; }
}
storage::StoreResult<std::unique_ptr<session::ProjectRuntime>> DesktopController::prepareRuntime(const project::ProjectSnapshot& source)
{
    return prepareRuntime(source, *store_, renderedPlayback_);
}
storage::StoreResult<std::unique_ptr<session::ProjectRuntime>> DesktopController::prepareRuntime(const project::ProjectSnapshot& source,
    const storage::ProjectStore& store, const std::optional<project::Project>& playback)
{
    try {
        if (session_) {
            const auto active = snapshot();
            if (active.generation == source.generation
                && !project::preservesMissingPlugins(*active.project, *source.project, runtime().missingInstances()))
                return storage::StoreError { "missing_plugin_edit", "누락 VST3의 장치·자동화·배선을 수정하려면 먼저 장치를 복원해주세요.", {} };
        }
        const auto missing = playback ? std::set<project::Id> {} : plugins::missingVst3Instances(*source.project, plugins_);
        return std::unique_ptr<session::ProjectRuntime>(std::make_unique<engine::TracktionProjectRuntime>(
            *engine_, source, store, plugins_, playback, std::nullopt, missing));
    }
    catch (const std::exception& error) { return storage::StoreError { "engine_prepare", error.what(), {} }; }
}
void DesktopController::timerCallback()
{
    if (previewReader_ && previewTransport_.hasStreamFinished()) stopPreview();

    if (editingLocked() || busy_ || checkpointPending_ || recoveryWriting_ || recoveryFailed_ || playbackRequest_ || snapshot().project->tracks.empty()) return;
    if (!dirty() && !inputActive() && !automationRecording()) return;
    const auto current = identity(snapshot());
    const auto kind = automationRecording() ? storage::RecoveryKind::automationTake
        : playing() || inputActive() ? storage::RecoveryKind::modelDraft : storage::RecoveryKind::pluginSnapshot;
    if (recoveryIdentity_ == current && recoveryKind_ == kind && !automationRecording() && !midiRecorder_->recording()) return;
    startRecoverySave(false, false);
}
void DesktopController::saveRecovery() { startRecoverySave(false, true); }
void DesktopController::failRecovery(const storage::StoreError& error)
{
    recoveryFailed_ = true; checkpointPending_ = false;
    recoveryStatus_ = juce::String::fromUTF8("자동 저장 중지 · 편집 유지 · 지금 복구 자료 저장으로 재시도: ") + juce::String::fromUTF8(error.message.c_str());
    if (onChange) onChange();
}
void DesktopController::startRecoverySave(bool checkpoint, bool manual)
{
    if (editingLocked() || busy_ || playbackRequest_) return;
    if (recoveryWriting_) {
        if (checkpoint) { checkpointPending_ = true; changed(juce::String::fromUTF8("요청 기록 전환을 위해 자동 저장 완료를 기다립니다. 편집은 아직 반영하지 않았습니다.")); }
        return;
    }
    if (manual) recoveryFailed_ = false;
    const auto source = snapshot(); storage::RecoveryRecord record; record.source = source; record.baseDocumentHash = documentHash_;
    std::optional<storage::CapturedProjectSnapshot> captured;
    if (automationTake_) { record.kind = storage::RecoveryKind::automationTake; record.automation = automationTake_->take; }
    else if (midiRecorder_->active() && midiRecorder_->recording()) {
        auto progress = midiRecorder_->recoveryBackup();
        if (const auto* error = std::get_if<storage::StoreError>(&progress)) { failRecovery(*error); return; }
        if (auto& backup = std::get<std::optional<engine::MidiBackup>>(progress)) {
            record.kind = storage::RecoveryKind::midiTake;
            record.midi = storage::RecoveryMidi { backup->id, midiRecorder_->recoveryTrack(), midiRecorder_->recoveryPosition(), std::move(backup->bytes) };
        }
    }
    else if (!playing() && !inputActive()) {
        busy_ = true; preparingRuntime_ = true;
        auto result = storage::captureProjectSnapshot(session_->editor(), runtime().pluginSnapshots());
        preparingRuntime_ = false; busy_ = false;
        if (const auto* error = std::get_if<storage::StoreError>(&result)) {
            failRecovery(*error); return;
        }
        record.kind = storage::RecoveryKind::pluginSnapshot; captured = std::get<storage::CapturedProjectSnapshot>(std::move(result));
    }
    recoveryWriting_ = true; checkpointPending_ = checkpoint;
    recoveryStatus_ = juce::String::fromUTF8("복구 자료 저장 중…"); if (onChange) onChange();
    if (checkpoint) changed(juce::String::fromUTF8("요청 기록을 새 세대로 전환 중입니다. 편집은 아직 반영하지 않았으며 완료 후 다시 시도해주세요."));
    const auto store = store_; const auto folder = folder_;
    io_.addJob([owner = std::weak_ptr(completion_), store, folder, source, record = std::move(record), captured = std::move(captured)]() mutable {
        storage::StoreResult<storage::RecoveryRecord> result;
        bool valid = true;
        if (captured) {
            auto prepared = storage::materialiseProjectSnapshot(*captured, source, *store);
            if (const auto* error = std::get_if<storage::StoreError>(&prepared)) { result = *error; valid = false; }
            else record.source = std::get<project::ProjectSnapshot>(std::move(prepared));
        }
        if (valid) result = storage::RecoveryStore(storage::filePath(folder)).save(record);
        post(owner, [source, folder, result = std::move(result)](DesktopController& self) mutable {
            self.recoveryWriting_ = false;
            if (self.folder_ != folder || self.snapshot().generation != source.generation) { self.checkpointPending_ = false; self.refreshRecoveries(); return; }
            if (const auto* error = std::get_if<storage::StoreError>(&result)) {
                self.failRecovery(*error); return;
            }
            auto saved = std::get<storage::RecoveryRecord>(std::move(result)); self.recoveryIdentity_ = identity(source); self.recoveryKind_ = saved.kind;
            self.recoveries_.records.insert(self.recoveries_.records.begin(), saved);
            while (self.recoveries_.records.size() > 17) self.recoveries_.records.pop_back();
            self.recoveryStatus_ = saved.kind == storage::RecoveryKind::pluginSnapshot ? juce::String::fromUTF8("자동 저장 완료 · 플러그인 전체 상태 포함")
                : saved.kind == storage::RecoveryKind::automationTake ? juce::String::fromUTF8("오토메이션 초안 보존 · 완료 전 기록은 별도 복구")
                : saved.kind == storage::RecoveryKind::midiTake ? juce::String::fromUTF8("진행 중 MIDI 원본 보존 · 미완료 파일로 내보내기 가능")
                : juce::String::fromUTF8("편집 초안 보존 · 재생·입력 중 플러그인 전체 상태는 미수집");
            if (self.checkpointPending_) {
                self.checkpointPending_ = false;
                const auto current = self.snapshot();
                if (identity(current) != identity(source) || current.project != source.project) {
                    // The checkpoint request arrived while an older autosave was
                    // already in flight. Persist the now-frozen current version.
                    self.startRecoverySave(true, true); return;
                }
                const bool clean = !self.dirty(); auto activated = self.session_->checkpoint(source, juce::Uuid().toString().toStdString());
                if (const auto* error = std::get_if<storage::StoreError>(&activated)) { self.recoveryStatus_ = juce::String::fromUTF8(error->message.c_str()); self.recoveryFailed_ = true; }
                else {
                    const auto generation = self.snapshot().generation;
                    for (auto& pending : self.pluginParameterEdits_)
                        if (pending.generation == source.generation) pending.generation = generation;

                    if (clean && self.saved_) self.saved_->source = self.snapshot();
                    if (self.automationTake_ && identity(self.automationTake_->source) == identity(source)) self.automationTake_->source = self.snapshot();
                    self.changed(juce::String::fromUTF8("요청 기록 전환 완료 · Undo와 실행 상태 유지 · 편집을 다시 시도해주세요."));
                }
            }
            if (self.onChange) self.onChange();
        });
    });
}
void DesktopController::refreshRecoveries()
{
    if (editingLocked() || busy_ || recoveryWriting_ || checkpointPending_) return;
    const auto source = snapshot(); const auto folder = folder_;
    io_.addJob([owner = std::weak_ptr(completion_), source, folder] {
        auto result = storage::RecoveryStore(storage::filePath(folder)).list();
        post(owner, [source, folder, result = std::move(result)](DesktopController& self) mutable {
            if (self.folder_ != folder || self.snapshot().generation != source.generation) return;
            if (const auto* error = std::get_if<storage::StoreError>(&result)) self.recoveryStatus_ = juce::String::fromUTF8(error->message.c_str());
            else {
                self.recoveries_ = std::get<storage::RecoveryListing>(std::move(result));
                if (!self.recoveries_.rejected.empty()) self.recoveryStatus_ = juce::String::fromUTF8("손상·누락 복구 항목 ") + juce::String(self.recoveries_.rejected.size()) + juce::String::fromUTF8("개를 보존했습니다. 유효한 이전 항목을 선택하세요.");
                else if (!self.recoveries_.records.empty()) self.recoveryStatus_ = juce::String::fromUTF8("복구 자료가 있습니다. 자동으로 프로젝트 파일을 덮어쓰지 않습니다.");
            }
            if (self.onChange) self.onChange();
        });
    });
}
bool DesktopController::canRestoreRecovery() const
{
    const bool blank = pristine_ && !saved_ && snapshot().project->tracks.empty();
    return !editingLocked() && !busy() && !recoveryWriting_ && !inputActive() && !hasPendingMidiBackup() && !playing() && (!dirty() || blank);
}
void DesktopController::restoreRecovery(std::int64_t sequence)
{
    if (!canRestoreRecovery()) { changed(juce::String::fromUTF8("현재 작업을 먼저 정지·저장한 뒤 복구 자료를 열어주세요.")); return; }
    busy_ = true; const auto source = snapshot(); const auto folder = folder_;
    io_.addJob([owner = std::weak_ptr(completion_), source, folder, sequence] {
        auto result = storage::RecoveryStore(storage::filePath(folder)).read(sequence);
        post(owner, [source, folder, result = std::move(result)](DesktopController& self) mutable {
            if (self.preparingRuntime_) { self.busy_ = false; self.changed(juce::String::fromUTF8("현재 실행 후보를 준비 중이어서 복구 열기를 취소했습니다.")); return; }
            if (self.folder_ != folder || identity(self.snapshot()) != identity(source)) { self.busy_ = false; return; }
            if (const auto* error = std::get_if<storage::StoreError>(&result)) { self.busy_ = false; self.changed(juce::String::fromUTF8(error->message.c_str())); return; }
            const auto& recovered = std::get<storage::RecoveryRecord>(result);
            self.preparingRuntime_ = true;
            try {
                auto candidate = std::make_unique<session::ProjectSession>(*recovered.source.project, juce::Uuid().toString().toStdString(),
                    [&self](const project::ProjectSnapshot& snapshot) { return self.prepareRuntime(snapshot); });
                if (recovered.automation) {
                    auto planned = project::planAutomationTake(*recovered.source.project, *recovered.automation,
                        [] { return juce::Uuid().toString().toStdString(); });
                    if (const auto* errors = std::get_if<project::ValidationIssues>(&planned)) throw std::runtime_error(errors->front().message);
                    const auto snapshot = candidate->editor().snapshot();
                    const auto applied = candidate->execute({ juce::Uuid().toString().toStdString(), snapshot.generation, snapshot.revision, std::get<project::Apply>(planned) });
                    if (!applied.accepted) throw std::runtime_error(applied.errors.front().message);
                }
                self.runtime().stop(); self.session_.swap(candidate); self.saved_.reset(); self.pristine_ = false; self.recoveryIdentity_.reset(); self.busy_ = false; self.preparingRuntime_ = false;
                self.changed(recovered.kind == storage::RecoveryKind::pluginSnapshot ? juce::String::fromUTF8("전체 상태 복구 완료 · 확인 후 저장하세요. 기존 프로젝트 파일은 유지했습니다.")
                    : juce::String::fromUTF8("편집 초안 복구 완료 · 플러그인 전체 상태는 미수집입니다. 확인 후 저장하세요."));
            } catch (const std::exception& error) { self.busy_ = false; self.preparingRuntime_ = false; self.changed(juce::String::fromUTF8(error.what())); }
        });
    });
}
void DesktopController::collectLocalCache()
{
    if (busy() || inputActive() || playing() || recoveryWriting_) return;
    busy_ = true; const auto source = snapshot(); const auto store = store_; auto pins = session_->editor().retainedProjects();
    for (const auto& record : recoveries_.records) pins.push_back(record.source.project);
    io_.addJob([owner = std::weak_ptr(completion_), source, store, pins = std::move(pins)] {
        auto result = store->collectLocalCache({}, pins);
        post(owner, [source, result = std::move(result)](DesktopController& self) {
            self.busy_ = false; if (self.snapshot().generation != source.generation) return;
            if (const auto* error = std::get_if<storage::StoreError>(&result)) self.recoveryStatus_ = juce::String::fromUTF8(error->message.c_str());
            else self.recoveryStatus_ = juce::String::fromUTF8("임시 캐시 ") + juce::String(std::get<storage::CacheCollection>(result).files) + juce::String::fromUTF8("개 정리 · 원본 자산·녹음·복구 자료 유지");
            if (self.onChange) self.onChange();
        });
    });
}
void DesktopController::exportRecoveryMidi(std::int64_t sequence, const juce::File& destination)
{
    if (busy() || inputActive() || recoveryWriting_) return;
    busy_ = true; const auto folder = folder_; const auto source = snapshot();
    io_.addJob([owner = std::weak_ptr(completion_), folder, source, sequence, destination] {
        storage::StoreResult<storage::RecoveryMidi> result = storage::RecoveryStore(storage::filePath(folder)).midi(sequence);
        if (const auto* midi = std::get_if<storage::RecoveryMidi>(&result)) {
            try {
                juce::MemoryInputStream stream(midi->bytes.data(), midi->bytes.size(), false); juce::MidiFile parsed;
                if (!parsed.readFrom(stream) || !parsed.getNumTracks()) throw std::runtime_error("MIDI 원본을 해석하지 못했습니다. 복구 자료는 보존했습니다.");
                const auto path = storage::filePath(destination);
                storage::detail::atomicWrite(path.parent_path(), path, std::string_view(midi->bytes.data(), midi->bytes.size()));
                const auto written = storage::detail::readText(path, 8 * 1024 * 1024);
                if (std::string_view(written) != std::string_view(midi->bytes.data(), midi->bytes.size())) throw std::runtime_error("내보낸 MIDI의 바이트 검증에 실패했습니다. 복구 원본은 보존했습니다.");
            } catch (const std::exception& error) { result = storage::StoreError { "midi_recovery_export", error.what(), {} }; }
        }
        post(owner, [folder, source, result = std::move(result)](DesktopController& self) {
            self.busy_ = false; if (self.folder_ != folder || self.snapshot().generation != source.generation) return;
            if (const auto* error = std::get_if<storage::StoreError>(&result)) self.recoveryStatus_ = juce::String::fromUTF8(error->message.c_str());
            else self.recoveryStatus_ = juce::String::fromUTF8("미완료 MIDI 원본 내보내기 완료 · 복구 자료는 계속 보존합니다.");
            if (self.onChange) self.onChange();
        });
    });
}
}
