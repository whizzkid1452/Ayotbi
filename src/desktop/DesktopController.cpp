#include "DesktopController.h"
#include "AudioClipPeak.h"
#include "NativePluginEditor.h"
#include "engine/DeviceUpdates.h"
#include "engine/ProjectEngineBehaviour.h"
#include "storage/JuceFilePath.h"

#include <cmath>
#include <limits>

namespace ayotbi::desktop {
namespace te = tracktion::engine;
namespace model = project;
namespace {

model::Ticks translateArrangementTick(model::Ticks position, std::int64_t offset)
{
    if (offset > 0 && position.value > std::numeric_limits<std::int64_t>::max() - offset)
        return { std::numeric_limits<std::int64_t>::max() };

    return { std::max<std::int64_t>(0, position.value + offset) };
}

class DesktopBehaviour final : public ayotbi::engine::ProjectEngineBehaviour {
public:
    bool autoInitialiseDeviceManager() override { return false; }
    bool shouldOpenAudioInputByDefault() override { return false; }
    bool shouldBypassedPluginsBeRemovedFromPlaybackGraph() override { return false; }
};

class DesktopStorage final : public te::PropertyStorage {
public:
    explicit DesktopStorage(juce::File folder) : PropertyStorage("Ayotbi"), folder_(std::move(folder)) {}
    juce::File getAppCacheFolder() override { return folder_.getChildFile("cache"); }
    juce::File getAppPrefsFolder() override { return folder_.getChildFile("preferences"); }
private:
    juce::File folder_;
};

class DesktopEngineUI final : public te::UIBehaviour {
public:
    DesktopEngineUI(engine::RecordingDiagnostics& diagnostics, DesktopController& controller)
        : diagnostics_(diagnostics), controller_(controller) {}

    std::unique_ptr<juce::Component> createPluginWindow(te::PluginWindowState& state) override
    {
        return createNativePluginEditor(controller_, state);
    }

    void showWarningAlert(const juce::String&, const juce::String& message) override { warning(message); }
    void showWarningMessage(const juce::String& message) override { warning(message); }
private:
    void warning(const juce::String& message) { diagnostics_.report(engine::RecordingFault::engineWarning); juce::Logger::writeToLog(message); }
    engine::RecordingDiagnostics& diagnostics_;
    DesktopController& controller_;
};

std::string newId() { return juce::Uuid().toString().toStdString(); }

model::Project newProject()
{
    model::Project project;
    project.id = newId();
    project.name = "새 프로젝트";
    return project;
}

storage::StoreResult<std::vector<ImportedAudio>> makeDemo(
    const juce::File& folder, storage::ProjectStore& store, const std::function<bool()>& cancelled)
{
    std::vector<ImportedAudio> imported;
    for (int index = 0; index < 2; ++index) {
        const int sampleRate = index == 0 ? 44100 : 48000;
        juce::TemporaryFile file(folder.getChildFile(index == 0 ? "Pulse.wav" : "Texture.wav"));
        if (folder.createDirectory().failed()) return storage::StoreError { "demo_io", "데모 폴더 생성 실패", {} };
        juce::WavAudioFormat wav;
        auto output = file.getFile().createOutputStream();
        if (!output) return storage::StoreError { "demo_io", "데모 파일 생성 실패", {} };
        std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(output.release(), sampleRate, 2, 24, {}, 0));
        if (!writer) return storage::StoreError { "demo_io", "데모 WAV 생성 실패", {} };
        juce::AudioBuffer<float> block(2, 4096);
        for (int position = 0; position < sampleRate * 6; position += block.getNumSamples()) {
            if (cancelled()) return storage::StoreError { "cancelled", "데모 생성 취소", {} };
            const int count = std::min(block.getNumSamples(), sampleRate * 6 - position);
            for (int sample = 0; sample < count; ++sample) {
                const double time = static_cast<double>(position + sample) / sampleRate;
                const double envelope = index == 0 ? std::exp(-std::fmod(time, 0.5) * 14) : 0.45 + 0.35 * std::sin(time * 3);
                const auto value = static_cast<float>(0.25 * envelope * std::sin(time * (index == 0 ? 220 : 330) * juce::MathConstants<double>::twoPi));
                block.setSample(0, sample, value); block.setSample(1, sample, value);
            }
            if (!writer->writeFromAudioSampleBuffer(block, 0, count))
                return storage::StoreError { "demo_io", "데모 WAV 쓰기 실패", {} };
        }
        if (!writer->flush()) return storage::StoreError { "demo_io", "데모 WAV 완료 실패", {} };
        writer.reset();
        auto result = importAudio(file.getFile(), folder, store, cancelled);
        if (const auto* error = std::get_if<storage::StoreError>(&result)) return *error;
        auto audio = std::get<ImportedAudio>(std::move(result));
        audio.name = index == 0 ? "Pulse · 44.1 kHz" : "Texture · 48 kHz";
        imported.push_back(std::move(audio));
    }
    return imported;
}

}

DesktopController::DesktopController(juce::File folder, juce::File pluginCatalogue)
    : folder_(std::move(folder)), store_(std::make_shared<storage::ProjectStore>(storage::filePath(folder_))),
      completion_(std::make_shared<Completion>(Completion { this }))
{
    engine_ = std::make_unique<te::Engine>(std::make_unique<DesktopStorage>(folder_.getChildFile(".local/engine")),
        std::make_unique<DesktopEngineUI>(diagnostics_, *this), std::make_unique<DesktopBehaviour>());
    engine_->getPropertyStorage().setProperty(te::SettingID::hasEnabledMidiDefaultDevs, true);
    recorder_ = std::make_unique<engine::AudioRecording>(*engine_, diagnostics_);
    recorder_->onFinished = [this](engine::AudioRecordingResult result) { finishInput(std::move(result)); };
    recorder_->onStopping = [this] {
        if (mixedInput_) midiRecorder_->transportStopping();
    };
    midiRecorder_ = std::make_unique<engine::MidiRecording>(*engine_);
    midiRecorder_->onFinished = [this](engine::MidiRecordingResult result) { finishMidiInput(std::move(result)); };
    catalogueFile_ = pluginCatalogue == juce::File {}
        ? juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Ayotbi/plugins/catalogue.xml")
        : std::move(pluginCatalogue);
    const auto catalogue = plugins::loadCatalogue(catalogueFile_);
    if (const auto* error = std::get_if<storage::StoreError>(&catalogue)) status_ = error->message;
    else registerPlugins(std::get<std::vector<juce::PluginDescription>>(catalogue));
    session_ = std::make_unique<session::ProjectSession>(newProject(), newId(), [this](const model::ProjectSnapshot& snapshot)
        -> storage::StoreResult<std::unique_ptr<session::ProjectRuntime>> {
        return prepareRuntime(snapshot);
    });
    startTimer(10000);
    if (!folder_.getChildFile("project.json").existsAsFile()) refreshRecoveries();
}

DesktopController::~DesktopController()
{
    stopTimer();
    stopPreview();
    previewThread_.stopThread(1000);
    renderCancelled_->store(true);
    automationTake_.reset();
    cancelled_->store(true);
    completion_->owner = nullptr;
    io_.removeAllJobs(true, -1);
    scm_.removeAllJobs(true, -1);
    midiRecorder_.reset();
    recorder_.reset();
    session_.reset();
    branchTransition_.reset();
    engine_.reset();
}

void DesktopController::post(std::weak_ptr<Completion> target, std::function<void(DesktopController&)> callback)
{
    juce::MessageManager::callAsync([target, deliver = std::move(callback)] {
        if (auto completion = target.lock(); completion && completion->owner) deliver(*completion->owner);
    });
}

model::ProjectSnapshot DesktopController::snapshot() const { return session_->editor().snapshot(); }
engine::TracktionProjectRuntime& DesktopController::runtime() const { return dynamic_cast<engine::TracktionProjectRuntime&>(session_->runtime()); }
juce::File DesktopController::audioFile(const std::string& hash) const { return juce::File(store_->contentPath(storage::ContentKind::audio, hash).string()); }
bool DesktopController::dirty() const { return !pluginParameterEdits_.empty() || automationRecording() || !saved_ || !saved_->matches(snapshot()); }
bool DesktopController::playing() const { return runtime().edit().getTransport().isPlaying(); }
bool DesktopController::audioDeviceOpen() const { return engine_->getDeviceManager().deviceManager.getCurrentAudioDevice() != nullptr; }

juce::String DesktopController::audioDeviceSummary() const
{
    auto* device = engine_->getDeviceManager().deviceManager.getCurrentAudioDevice();
    if (device == nullptr) return juce::String::fromUTF8("오디오 출력 꺼짐");

    return juce::String(device->getCurrentSampleRate() / 1000.0, 1) + " kHz · " + juce::String(device->getCurrentBufferSizeSamples())
        + juce::String::fromUTF8(" 샘플");
}
double DesktopController::positionSeconds() const { return runtime().edit().getTransport().getPosition().inSeconds(); }
bool DesktopController::canUndo() const { return session_->editor().canUndo(); }
bool DesktopController::canRedo() const { return session_->editor().canRedo(); }
bool DesktopController::inputActive() const { return recorder_->active() || midiRecorder_->active() || recordingSource_.has_value(); }
bool DesktopController::recording() const { return recorder_->recording() || midiRecorder_->recording(); }
void DesktopController::changed(juce::String status)
{
    if (status.isNotEmpty() && (status == versionStatus_ || status == branchStatus_ || status == remoteStatus_ || status == versionReviewStatus_))
        logGit(status);
    status_ = std::move(status);
    refreshPluginEditorAvailability();
    if (onChange) onChange();
}

void DesktopController::logGit(const juce::String& message)
{
    const auto line = juce::Time::getCurrentTime().formatted("%H:%M:%S") + "  " + message.replace("\n", "\n          ");
    if (!gitLog_.empty() && gitLog_.back() == line) return;
    gitLog_.push_back(line);
    while (gitLog_.size() > 500) gitLog_.pop_front();
    ++gitLogRevision_;
}

std::optional<model::ValidationIssue> DesktopController::editBlocker() const
{
    if (editingLocked()) return model::ValidationIssue { "request", "editing_locked", "진행 중인 작업을 마치거나 읽기 전용 청취를 종료한 뒤 편집해주세요." };
    if (preparingRuntime_) return model::ValidationIssue { "request", "session_busy", "실행 후보 준비를 마친 뒤 편집해주세요." };
    if (checkpointPending_) return model::ValidationIssue { "request", "checkpoint_pending", "요청 기록 전환 중입니다. 완료 후 편집을 다시 시도해주세요." };
    if (automationRecording()) return model::ValidationIssue { "request", "automation_recording", "오토메이션 기록을 완료하거나 취소한 뒤 편집해주세요." };
    if (inputActive()) return model::ValidationIssue { "request", "input_active", "입력 모니터링·녹음을 먼저 정지해주세요." };
    return std::nullopt;
}

bool DesktopController::execute(model::EditAction action, std::optional<model::Id> undoGroup)
{
    if (const auto issue = editBlocker()) {
        changed(juce::String::fromUTF8(issue->message.c_str()));
        return false;
    }
    if (!applyPluginParameterEdits()) return false;

    const auto current = snapshot();
    return commitEdit({ newId(), current.generation, current.revision, std::move(action), 1, std::move(undoGroup) }).accepted;
}

model::EditPreviewResult DesktopController::previewEdit(const model::EditRequest& request) const
{
    if (const auto issue = editBlocker()) return model::ValidationIssues { *issue };
    if (!pluginParameterEdits_.empty())
        return model::ValidationIssues { { "request", "plugin_edits_pending", "Wait for pending native plugin edits before planning" } };

    return session_->preview(request);
}

std::optional<model::EditResult> DesktopController::editResult(const model::Id& generation, const model::Id& requestId) const
{
    if (snapshot().generation != generation) return std::nullopt;
    return session_->editor().resultFor(requestId);
}

model::EditResult DesktopController::executeEdit(const model::EditRequest& request)
{
    const auto current = snapshot();
    // Replays still pass through Editor's fingerprint check, including during a checkpoint.
    if (editResult(request.generation, request.requestId)) return session_->execute(request);
    if (const auto issue = editBlocker()) return { false, current.revision, {}, { *issue } };
    if (!pluginParameterEdits_.empty())
        return { false, current.revision, {}, { { "request", "plugin_edits_pending", "Wait for pending native plugin edits before applying" } } };

    return commitEdit(request);
}

model::EditResult DesktopController::commitEdit(const model::EditRequest& request)
{
    if (session_->editor().requestCapacityReached() && !editResult(request.generation, request.requestId)) {
        const auto revision = snapshot().revision;
        startRecoverySave(true, true);
        return { false, revision, {}, { { "request", "request_capacity", "Request history is full and a checkpoint was requested" } } };
    }

    const auto openEditors = openPluginEditors();
    const auto current = snapshot();
    const auto position = positionSeconds();
    const auto loop = playbackLoop();
    const bool wasPlaying = playing();
    const auto* previousRuntime = &session_->runtime();
    const auto result = [&] {
        juce::ScopedValueSetter<bool> preparing(preparingRuntime_, true);
        return session_->execute(request);
    }();
    if (!result.accepted) {
        changed(result.errors.empty() ? juce::String::fromUTF8("편집 실패") : juce::String::fromUTF8(result.errors.front().message.c_str()));
        return result;
    }
    const bool replaced = &session_->runtime() != previousRuntime;
    if (!result.changedPaths.empty()) pristine_ = false;
    if (replaced) {
        const auto after = snapshot();
        const auto offset = after.project->barOne.value - current.project->barOne.value;
        if (offset != 0 && loop) {
            playbackLoop_->range.begin = translateArrangementTick(loop->begin, offset);
            playbackLoop_->range.end = translateArrangementTick(loop->end, offset);
            if (!playbackLoop()) {
                playbackLoop_.reset();
                punchEnabled_ = false;
            }
        }
        applyPlaybackLoop();
        applyMetronome();

        auto restoredPosition = position;
        if (current.project->tempoMap != after.project->tempoMap || offset != 0) {
            if (const auto tick = model::ticksAtSeconds(*current.project, position))
                restoredPosition = model::secondsAtTicks(*after.project, translateArrangementTick(*tick, offset));
        }
        seek(restoredPosition);
        restorePluginEditors(openEditors);
    }
    changed(juce::String::fromUTF8("편집 반영됨"));
    if (replaced && wasPlaying && !playing()) { playbackRequest_.reset(); playPause(); }
    return result;
}

bool DesktopController::editTempo(double bpm, const model::ProjectSnapshot& expected, model::Ticks position)
{
    return applyTimeMapEdit(model::planTempoEdit(*expected.project, bpm, position, newId()), expected);
}

bool DesktopController::editMeter(int numerator, int denominator, const model::ProjectSnapshot& expected, model::Ticks position)
{
    return applyTimeMapEdit(model::planMeterEdit(*expected.project, numerator, denominator, position, newId()), expected);
}

bool DesktopController::removeTimePoint(model::TimeMapKind kind, model::Ticks position, const model::ProjectSnapshot& expected)
{
    return applyTimeMapEdit(model::planRemoveTimePoint(*expected.project, kind, position), expected);
}

bool DesktopController::applyTimeMapEdit(std::variant<model::Apply, model::ValidationIssues> planned,
    const model::ProjectSnapshot& expected)
{
    const auto current = snapshot();
    if (current.generation != expected.generation || current.revision != expected.revision) {
        changed(juce::String::fromUTF8("BPM·박자표 편집 중 프로젝트가 바뀌었습니다. 다시 시도해주세요."));
        return false;
    }

    if (const auto* issues = std::get_if<model::ValidationIssues>(&planned)) {
        changed(juce::String::fromUTF8(issues->front().message.c_str()));
        return false;
    }

    return execute(std::get<model::Apply>(std::move(planned)));
}

model::GridDivision DesktopController::gridDivision() const
{
    return model::gridStep(*snapshot().project, gridDivision_) ? gridDivision_ : model::GridDivision::quarter;
}

void DesktopController::setTimelineZoom(double pixelsPerSecond)
{
    timelineZoom_ = juce::jlimit(24.0, 240.0, pixelsPerSecond);
}

model::Ticks DesktopController::snapArrangementPosition(const model::Project& project, model::Ticks position) const
{
    return model::snapTimelineTicks(project, position, gridDivision(), timelineZoom_);
}

void DesktopController::setGridDivision(model::GridDivision division)
{
    if (gridDivision_ == division || !model::gridStep(*snapshot().project, division)) return;

    gridDivision_ = division;
    if (onChange) onChange();
}

bool DesktopController::applyClipCommands(model::ClipEditPlan planned, const model::ProjectSnapshot& expected)
{
    const auto current = snapshot();
    if (current.generation != expected.generation || current.revision != expected.revision) {
        changed(juce::String::fromUTF8("클립 편집 중 프로젝트가 바뀌었습니다. 다시 시도해주세요."));
        return false;
    }

    if (const auto* issues = std::get_if<model::ValidationIssues>(&planned)) {
        changed(juce::String::fromUTF8(issues->front().message.c_str()));
        return false;
    }

    return execute(std::get<model::Apply>(std::move(planned)));
}

bool DesktopController::editClip(const model::AudioClipEdit& edit, const model::ProjectSnapshot& expected)
{
    const auto current = snapshot();
    if (current.generation != expected.generation || current.revision != expected.revision) {
        changed(juce::String::fromUTF8("편집 중 프로젝트가 바뀌었습니다. 다시 시도해주세요.")); return false;
    }
    auto planned = model::planAudioClipEdit(*current.project, edit);
    if (const auto* errors = std::get_if<model::ValidationIssues>(&planned)) {
        changed(errors->empty() ? juce::String::fromUTF8("클립 편집 실패") : juce::String(errors->front().message)); return false;
    }
    return execute(std::get<model::Apply>(std::move(planned)));
}

void DesktopController::normalizeAudioClipPeak(const model::Id& id, double targetDbfs)
{
    if (const auto issue = editBlocker()) {
        changed(juce::String::fromUTF8(issue->message.c_str()));
        return;
    }
    if (!std::isfinite(targetDbfs) || targetDbfs < -60.0 || targetDbfs > 0.0) {
        changed(juce::String::fromUTF8("목표 피크를 -60~0 dBFS로 입력해주세요."));
        return;
    }
    if (busy() || !applyPluginParameterEdits()) return;

    const auto source = snapshot();
    const auto found = source.project->audioClips.find(id);
    if (found == source.project->audioClips.end()) {
        changed(juce::String::fromUTF8("정규화할 오디오 클립을 선택해주세요."));
        return;
    }

    const auto clip = found->second;
    const auto asset = source.project->assets.at(clip.assetHash);
    const auto file = audioFile(clip.assetHash);
    busy_ = true;
    changed(juce::String::fromUTF8("클립 원본 피크를 분석하는 중…"));
    io_.addJob([owner = std::weak_ptr(completion_), source, id, clip, asset, file, targetDbfs, cancel = cancelled_] {
        auto result = analyzeAudioClipPeak(file, clip, asset, [cancel] { return cancel->load(); });
        post(owner, [source, id, targetDbfs, result = std::move(result)](DesktopController& self) {
            self.busy_ = false;
            if (const auto* error = std::get_if<storage::StoreError>(&result)) {
                self.changed(juce::String::fromUTF8(error->message.c_str()));
                return;
            }

            const auto gainDb = targetDbfs - 20.0 * std::log10(std::get<double>(result));
            self.editClip(model::GainAudioClip { id, gainDb }, source);
        });
    });
}

void DesktopController::addImported(const std::vector<ImportedAudio>& audio, std::optional<ImportPlacement> placement)
{
    const auto sourceProject = snapshot().project;
    auto order = sourceProject->trackOrder;
    if (placement && !placement->track.empty()) {
        const auto track = sourceProject->tracks.find(placement->track);
        if (track == sourceProject->tracks.end() || track->second.kind != model::TrackKind::audio) {
            changed(juce::String::fromUTF8("가져올 위치의 오디오 트랙을 다시 선택해주세요."));
            return;
        }
    }

    model::Apply apply;
    std::set<std::string> added;
    for (std::size_t index = 0; index < audio.size(); ++index) {
        const auto& source = audio[index];
        auto trackId = placement ? placement->track : model::Id {};
        if (trackId.empty()) {
            trackId = newId();
            model::Track track;
            track.name = source.name;
            model::Route route;
            route.sourceTrackId = trackId;
            apply.commands.push_back(model::Put<model::Track> { trackId, track });
            apply.commands.push_back(model::Put<model::Route> { newId(), route });
            order.push_back(trackId);
        }

        if (!sourceProject->assets.contains(source.hash) && added.insert(source.hash).second)
            apply.commands.push_back(model::Put<model::AudioAsset> { source.hash, source.asset });
        model::AudioClip clip;
        clip.trackId = trackId; clip.assetHash = source.hash; clip.sourceLength = source.asset.length;
        clip.position = placement ? placement->position
            : model::Ticks { static_cast<std::int64_t>(index) * sourceProject->ticksPerQuarter * 2 };
        apply.commands.push_back(model::Put<model::AudioClip> { newId(), clip });
    }
    if (order != sourceProject->trackOrder) apply.commands.push_back(model::SetTrackOrder { order });
    if (execute(std::move(apply))) changed(juce::String::fromUTF8("가져오기 완료 · 원본 샘플레이트 유지"));
}

void DesktopController::importFile(const juce::File& file, std::optional<ImportPlacement> placement)
{
    startAudioImport(file, false, [placement = std::move(placement)](DesktopController& self, const ImportedAudio& audio) {
        self.addImported({ audio }, placement);
    });
}

void DesktopController::recoverRecording(const juce::File& file)
{
    startAudioImport(file, true, [](DesktopController& self, const ImportedAudio& audio) { self.addImported({ audio }); });
}

void DesktopController::startAudioImport(const juce::File& file, bool recover, AudioImportCompletion publish)
{
    if (editingLocked()) { changed(juce::String::fromUTF8("진행 중인 작업을 마치거나 읽기 전용 청취를 종료해주세요.")); return; }
    if (busy()) return;
    if (inputActive()) { changed(juce::String::fromUTF8("입력 모니터링·녹음을 먼저 정지해주세요.")); return; }
    busy_ = true;
    changed(recover ? juce::String::fromUTF8("중단된 녹음 복구 중…") : juce::String::fromUTF8("오디오 변환·저장 중…"));
    const auto generation = snapshot().generation;
    const auto store = store_;
    const auto scratch = folder_.getChildFile(".local/import");
    const auto cancel = cancelled_;
    io_.addJob([target = std::weak_ptr(completion_), store, scratch, file, generation, cancel, recover, publish = std::move(publish)] {
        const auto cancelled = [cancel] { return cancel->load(); };
        auto imported = recover ? recoverAudioRecording(file, scratch, *store, cancelled) : importAudio(file, scratch, *store, cancelled);
        post(target, [result = std::move(imported), generation, publish](DesktopController& self) {
            self.busy_ = false;
            if (self.snapshot().generation != generation) { self.changed(juce::String::fromUTF8("이전 프로젝트의 가져오기를 무시했습니다.")); return; }
            if (const auto* error = std::get_if<storage::StoreError>(&result)) { self.changed(error->message); return; }
            publish(self, std::get<ImportedAudio>(result));
        });
    });
}

void DesktopController::createProject()
{
    if (busy() || inputActive() || recoveryWriting_ || hasPendingMidiBackup()) return;
    if (!applyPluginParameterEdits()) return;
    if (!canCloseWithoutSaving()) {
        changed(juce::String::fromUTF8("현재 프로젝트를 저장한 뒤 새 프로젝트를 만들어주세요."));
        return;
    }

    const auto folder = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("Ayotbi/Projects").getChildFile(juce::Uuid().toString());
    auto store = std::make_shared<storage::ProjectStore>(storage::filePath(folder));
    try {
        juce::ScopedValueSetter<bool> preparing(preparingRuntime_, true);
        auto candidate = std::make_unique<session::ProjectSession>(newProject(), newId(),
            [this, store](const model::ProjectSnapshot& source) { return prepareRuntime(source, *store); });
        activateProject(std::move(candidate), std::move(store), folder, {});
    } catch (const std::exception& error) {
        changed(juce::String::fromUTF8(error.what()));
        return;
    }

    changed(juce::String::fromUTF8("새 프로젝트 · 소리를 가져와 시작하세요."));
}

void DesktopController::activateProject(std::unique_ptr<session::ProjectSession> session,
    std::shared_ptr<storage::ProjectStore> store, juce::File folder, std::optional<std::string> hash)
{
    stop();
    if (folder != folder_ || renderListening_) {
        lastRenderFolder_ = juce::File {};
        renderStatus_.clear();
        renderProgress_->store(0);
    }
    session_ = std::move(session);
    store_ = std::move(store);
    automationArm_.reset();
    folder_ = std::move(folder);
    missingMedia_.reset();
    missingMediaFolder_ = juce::File {};
    renderListening_ = false;
    renderedPlayback_.reset();

    versionRepository_.reset();
    versionHistory_.clear();
    versionGraph_ = {};
    versionAuthor_.reset();
    versionAuthorLoaded_ = false;
    remoteLinkLoaded_ = false;
    remoteCounts_.reset();
    workingChanges_.clear();
    workingKey_.reset();
    ++workingChangesRevision_;
    versionGraphReference_.clear();
    versionStatus_ = juce::String::fromUTF8("새 프로젝트의 버전 이력을 확인해주세요.");
    clearVersionReview();
    branches_.clear();
    branchStatus_ = juce::String::fromUTF8("브랜치 목록을 확인해주세요.");
    remoteLink_.reset();
    ++remoteLinkRevision_;
    pulledFolder_ = juce::File();
    remoteStatus_ = juce::String::fromUTF8("저장한 원격 연결을 확인해주세요.");

    documentHash_ = std::move(hash);
    saved_ = documentHash_ ? std::optional(storage::SavedProjectSnapshot { *documentHash_, snapshot() }) : std::nullopt;
    pristine_ = true;
    recoveryIdentity_.reset();
    recoveryFailed_ = false;
    recoveries_ = {};
    recoveryStatus_ = juce::String::fromUTF8("10초마다 자동 저장 · 프로젝트 파일과 Undo 유지");
}

void DesktopController::createDemo()
{
    if (editingLocked()) { changed(juce::String::fromUTF8("진행 중인 작업을 마치거나 읽기 전용 청취를 종료해주세요.")); return; }
    if (busy() || !snapshot().project->tracks.empty()) return;
    busy_ = true;
    changed(juce::String::fromUTF8("데모 오디오 생성 중…"));
    const auto store = store_;
    const auto scratch = folder_.getChildFile(".local/import");
    const auto generation = snapshot().generation;
    const auto cancel = cancelled_;
    io_.addJob([target = std::weak_ptr(completion_), store, scratch, generation, cancel] {
        auto demo = makeDemo(scratch, *store, [cancel] { return cancel->load(); });
        post(target, [result = std::move(demo), generation](DesktopController& self) {
            self.busy_ = false;
            if (self.snapshot().generation != generation) { self.changed(juce::String::fromUTF8("이전 프로젝트의 데모를 무시했습니다.")); return; }
            if (const auto* error = std::get_if<storage::StoreError>(&result)) { self.changed(error->message); return; }
            self.addImported(std::get<std::vector<ImportedAudio>>(result));
        });
    });
}

void DesktopController::requestSave(SaveCompletion onSaved)
{
    if (!canSaveProject()) return;

    if (!documentHash_ && onChooseSaveLocation) onChooseSaveLocation(std::move(onSaved));
    else save(std::move(onSaved));
}

void DesktopController::save(SaveCompletion onSaved)
{
    if (!applyPluginParameterEdits()) return;

    if (editingLocked()) { changed(juce::String::fromUTF8("진행 중인 작업을 마치거나 읽기 전용 청취를 종료해주세요.")); return; }
    if (busy()) return;
    if (inputActive()) { changed(juce::String::fromUTF8("입력 모니터링·녹음을 먼저 정지한 뒤 저장해주세요.")); return; }
    stop();
    auto captured = [&] {
        juce::ScopedValueSetter<bool> preparing(preparingRuntime_, true);
        return storage::captureProjectSnapshot(session_->editor(), runtime().pluginSnapshots());
    }();
    if (const auto* error = std::get_if<storage::StoreError>(&captured)) { changed(error->message); return; }
    busy_ = true;
    changed(juce::String::fromUTF8("프로젝트 저장 중…"));
    const auto store = store_;
    const auto dispatch = snapshot();
    const auto expected = documentHash_;
    io_.addJob([target = std::weak_ptr(completion_), store, dispatch, expected,
        capture = std::get<storage::CapturedProjectSnapshot>(std::move(captured)), onSaved = std::move(onSaved)] {
        auto written = storage::saveProjectSnapshot(capture, dispatch, *store, expected);
        post(target, [result = std::move(written), generation = dispatch.generation, onSaved](DesktopController& self) {
            self.busy_ = false;
            if (self.snapshot().generation != generation) { self.changed(juce::String::fromUTF8("이전 프로젝트 저장 완료")); return; }
            if (const auto* error = std::get_if<storage::StoreError>(&result)) { self.changed(error->message); return; }
            self.saved_ = std::get<storage::SavedProjectSnapshot>(result);
            self.documentHash_ = self.saved_->documentHash;
            self.changed(self.dirty() ? juce::String::fromUTF8("이전 편집까지 저장됨 · 추가 변경 있음") : juce::String::fromUTF8("프로젝트 저장 완료"));
            if (onSaved) onSaved(*self.saved_);
        });
    });
}

void DesktopController::saveAs(const juce::File& destination, SaveCompletion onSaved)
{
    if (!canSaveProject() || !applyPluginParameterEdits()) return;
    if (hasPendingMidiBackup()) {
        changed(juce::String::fromUTF8("보존 중인 MIDI 원본을 먼저 내보내주세요."));
        return;
    }
    if (destination == juce::File {} || destination == folder_ || destination.isAChildOf(folder_)) {
        changed(juce::String::fromUTF8("현재 프로젝트 폴더 밖에 새 이름으로 저장해주세요."));
        return;
    }

    stop();
    auto captured = [&] {
        juce::ScopedValueSetter<bool> preparing(preparingRuntime_, true);
        return storage::captureProjectSnapshot(session_->editor(), runtime().pluginSnapshots());
    }();
    if (const auto* error = std::get_if<storage::StoreError>(&captured)) {
        changed(error->message);
        return;
    }

    const auto dispatch = snapshot();
    const auto sourceFolder = folder_;
    const auto name = destination.getFileName();
    storage::ProjectCopyDestination copy {
        storage::filePath(destination),
        { documentHash_ ? newId() : dispatch.project->id, name.toStdString() },
        session_->editor().retainedProjects(),
        [lifetime = cancelled_] { return lifetime->load(); }
    };
    busy_ = true;
    changed(juce::String::fromUTF8("선택한 폴더에 프로젝트를 저장하는 중…"));
    io_.addJob([owner = std::weak_ptr(completion_), source = store_, dispatch, sourceFolder, destination, copy = std::move(copy),
        capture = std::get<storage::CapturedProjectSnapshot>(std::move(captured)), onSaved = std::move(onSaved)] {
        auto saved = storage::saveProjectCopy(capture, dispatch, *source, copy);
        post(owner, [saved = std::move(saved), dispatch, sourceFolder, destination, onSaved](DesktopController& self) mutable {
            self.busy_ = false;
            if (const auto* error = std::get_if<storage::StoreError>(&saved)) {
                self.changed(error->code == "copy_destination"
                    ? juce::String::fromUTF8("이미 있는 항목은 덮어쓸 수 없습니다. 새 프로젝트 이름을 선택해주세요.")
                    : juce::String::fromUTF8(error->message.c_str()));
                return;
            }

            auto& stored = std::get<storage::StoredProject>(saved);
            const auto current = self.snapshot();
            if (self.folder_ != sourceFolder || !storage::SavedProjectSnapshot { stored.documentHash, dispatch }.matches(current)
                || !self.pluginParameterEdits_.empty()) {
                self.changed(juce::String::fromUTF8("저장 중 편집이 추가되어 현재 프로젝트를 유지합니다. 저장된 사본은 ")
                    + destination.getFullPathName());
                return;
            }

            try {
                juce::ScopedValueSetter<bool> preparing(self.preparingRuntime_, true);
                const auto transport = self.transportSettings();
                const auto position = self.positionSeconds();
                auto store = std::make_shared<storage::ProjectStore>(storage::filePath(destination));
                auto editor = self.session_->editor().copiedForSaveAs(std::move(stored.project), newId());
                auto candidate = std::make_unique<session::ProjectSession>(std::move(editor),
                    [&self, store](const model::ProjectSnapshot& snapshot) { return self.prepareRuntime(snapshot, *store); });
                self.activateProject(std::move(candidate), std::move(store), destination, std::move(stored.documentHash));
                self.restoreTransportSettings(transport);
                self.seek(position);
            } catch (const std::exception& error) {
                self.changed(juce::String::fromUTF8("사본은 저장됐지만 열 수 없습니다. ") + juce::String::fromUTF8(error.what()));
                return;
            }

            if (self.onProjectSavedAs) self.onProjectSavedAs();
            self.changed(juce::String::fromUTF8("프로젝트 저장 완료"));
            if (onSaved) onSaved(*self.saved_);
        });
    });
}

void DesktopController::open(const juce::File& folder)
{
    openProjectFolder(folder, TemplateOpen::savedProject);
}

void DesktopController::openProjectFolder(const juce::File& folder, TemplateOpen mode)
{
    if (!applyPluginParameterEdits()) return;

    if (busy()) return;
    if (inputActive()) { changed(juce::String::fromUTF8("입력 모니터링·녹음을 먼저 정지해주세요.")); return; }
    if (hasPendingMidiBackup()) { changed(juce::String::fromUTF8("보존 중인 MIDI 원본을 먼저 내보내주세요.")); return; }
    if (!canCloseWithoutSaving()) { changed(juce::String::fromUTF8("현재 프로젝트를 먼저 저장한 뒤 열어주세요.")); return; }
    busy_ = true;
    missingMedia_.reset();
    missingMediaFolder_ = juce::File {};
    changed(juce::String::fromUTF8("프로젝트 읽는 중…"));
    const auto dispatch = snapshot();
    io_.addJob([target = std::weak_ptr(completion_), folder, dispatch, mode] {
        auto selected = folder; std::shared_ptr<storage::ProjectStore> store;
        storage::StoreResult<storage::StoredProject> loadedProject;
        std::optional<storage::MissingAudioReport> missingMedia;
        try {
            auto root = storage::filePath(folder);
            const bool managedMain = std::filesystem::is_directory(root / ".git") && std::filesystem::exists(root / ".git/ayotbi-project.json");
            const bool managedLinked = std::filesystem::is_regular_file(root / ".git") && std::filesystem::exists(root / ".local/ayotbi-workspace.json");
            if (managedMain || managedLinked) {
                auto active = version::GitRepository(root).activeWorkspace();
                if (const auto* error = std::get_if<storage::StoreError>(&active)) throw *error;
                root = std::get<std::filesystem::path>(std::move(active));
                selected = storage::juceFile(root);
            }
            store = std::make_shared<storage::ProjectStore>(root);
            loadedProject = store->load();
            if (const auto* error = std::get_if<storage::StoreError>(&loadedProject); error && error->code == "missing_content") {
                auto report = store->missingAudio();
                if (auto* missing = std::get_if<storage::MissingAudioReport>(&report); missing && !missing->assets.empty())
                    missingMedia = std::move(*missing);
            }
        } catch (const storage::StoreError& error) { loadedProject = error; }
        catch (const std::exception& error) { loadedProject = storage::StoreError { "project_open", error.what(), {} }; }
        post(target, [result = std::move(loadedProject), missing = std::move(missingMedia), store, folder = selected, dispatch, mode](DesktopController& self) {
            if (self.preparingRuntime_) { self.busy_ = false; self.changed(juce::String::fromUTF8("현재 실행 후보를 준비 중이어서 이전 열기 요청을 취소했습니다.")); return; }
            const auto current = self.snapshot();
            if (current.generation != dispatch.generation || current.revision != dispatch.revision) {
                self.busy_ = false;
                self.changed(juce::String::fromUTF8("읽는 동안 편집이 변경되어 프로젝트 열기를 취소했습니다.")); return;
            }
            if (const auto* error = std::get_if<storage::StoreError>(&result)) {
                self.busy_ = false;
                if (!missing) {
                    self.changed(error->message);
                    return;
                }

                self.missingMedia_ = std::move(missing);
                self.missingMediaFolder_ = folder;
                self.changed(juce::String::fromUTF8("누락된 오디오를 다시 연결한 뒤 프로젝트를 엽니다."));
                if (self.onMissingMedia) self.onMissingMedia();
                return;
            }
            auto& loaded = std::get<storage::StoredProject>(result);
            try {
                juce::ScopedValueSetter<bool> preparing(self.preparingRuntime_, true);
                auto candidate = std::make_unique<session::ProjectSession>(std::move(loaded.project), newId(),
                    [&self, store](const project::ProjectSnapshot& source) { return self.prepareRuntime(source, *store); });
                const auto hash = mode == TemplateOpen::draft ? std::nullopt : std::optional(loaded.documentHash);
                self.activateProject(std::move(candidate), store, folder, hash);
            } catch (const std::exception& error) {
                self.busy_ = false;
                self.changed(juce::String::fromUTF8(error.what()));
                return;
            }
            self.busy_ = false;
            self.refreshRecoveries();
            const auto& missingPlugins = self.missingPluginInstances();
            if (!missingPlugins.empty()) {
                const auto currentSong = self.snapshot();
                const auto impact = model::missingPluginImpact(*currentSong.project, missingPlugins);
                self.changed(juce::String::fromUTF8("누락된 VST3 ") + juce::String(static_cast<int>(missingPlugins.size()))
                    + juce::String::fromUTF8("개 · 정상 트랙을 편집하고 저장할 수 있습니다."));
                if (self.onMissingPlugins) self.onMissingPlugins(*currentSong.project, impact);
                return;
            }
            self.changed(loaded.recovered ? juce::String::fromUTF8("이전 정상 저장에서 복구했습니다.") : juce::String::fromUTF8("프로젝트 열기 완료"));
        });
    });
}

void DesktopController::relinkMissingAudio(std::string hash, const juce::File& source)
{
    if (busy() || inputActive() || !missingMedia_) return;

    const auto folder = missingMediaFolder_;
    const auto documentHash = missingMedia_->documentHash;
    const auto dispatch = snapshot();
    busy_ = true;
    changed(juce::String::fromUTF8("선택한 오디오의 해시를 확인하는 중…"));
    io_.addJob([owner = std::weak_ptr(completion_), folder, source, hash = std::move(hash), documentHash, dispatch, lifetime = cancelled_] {
        storage::ProjectStore store(storage::filePath(folder));
        const auto result = store.relinkAudio(hash, storage::filePath(source), documentHash, [lifetime] { return lifetime->load(); });
        post(owner, [result, folder, dispatch](DesktopController& self) {
            self.busy_ = false;
            const auto current = self.snapshot();
            if (current.generation != dispatch.generation || current.revision != dispatch.revision) return;

            if (const auto* error = std::get_if<storage::StoreError>(&result)) {
                self.changed(error->code == "replacement_hash_mismatch"
                    ? juce::String::fromUTF8("선택한 파일의 해시가 다릅니다. 이 프로젝트의 원본 WAV를 선택해주세요.")
                    : juce::String::fromUTF8(error->message.c_str()));
                return;
            }

            self.open(folder);
        });
    });
}

void DesktopController::packProject(const juce::File& destination)
{
    if (busy() || inputActive() || editingLocked()) return;
    if (dirty() || !documentHash_) {
        requestSave([this, destination](const storage::SavedProjectSnapshot& saved) {
            if (saved.matches(snapshot()) && !dirty()) packProject(destination);
            else changed(juce::String::fromUTF8("저장 중 편집이 바뀌었습니다. 다시 패킹해주세요."));
        });
        return;
    }

    busy_ = true;
    changed(juce::String::fromUTF8("프로젝트와 오디오를 휴대용 폴더에 모으는 중…"));
    io_.addJob([owner = std::weak_ptr(completion_), store = store_, destination,
        documentHash = *documentHash_, lifetime = cancelled_] {
        const auto packed = store->pack(storage::filePath(destination), documentHash, [lifetime] { return lifetime->load(); });
        post(owner, [packed](DesktopController& self) {
            self.busy_ = false;
            if (const auto* error = std::get_if<storage::StoreError>(&packed)) self.changed(error->message);
            else self.changed(juce::String::fromUTF8("휴대용 프로젝트 저장 완료 · ")
                + storage::juceFile(std::get<std::filesystem::path>(packed)).getFullPathName());
        });
    });
}

void DesktopController::saveProjectTemplate(const juce::File& destination, storage::ProjectIdentity identity,
    std::function<void()> onPacked)
{
    if (busy() || inputActive() || editingLocked() || !applyPluginParameterEdits()) return;

    stop();
    auto captured = [&] {
        juce::ScopedValueSetter<bool> preparing(preparingRuntime_, true);
        return storage::captureProjectSnapshot(session_->editor(), runtime().pluginSnapshots());
    }();
    if (const auto* error = std::get_if<storage::StoreError>(&captured)) {
        changed(error->message);
        return;
    }

    const auto dispatch = snapshot();
    busy_ = true;
    changed(juce::String::fromUTF8("템플릿을 저장하는 중…"));
    io_.addJob([owner = std::weak_ptr(completion_), store = store_, destination, dispatch,
        capture = std::get<storage::CapturedProjectSnapshot>(std::move(captured)), lifetime = cancelled_,
        identity = std::move(identity), onPacked = std::move(onPacked)] {
        const auto packed = [&]() -> storage::StoreResult<std::filesystem::path> {
            const auto materialised = storage::materialiseProjectSnapshot(capture, dispatch, *store);
            if (const auto* error = std::get_if<storage::StoreError>(&materialised)) return *error;

            return store->packSnapshot(storage::filePath(destination), std::get<project::ProjectSnapshot>(materialised),
                identity, [lifetime] { return lifetime->load(); });
        }();
        post(owner, [packed, onPacked](DesktopController& self) {
            self.busy_ = false;
            if (const auto* error = std::get_if<storage::StoreError>(&packed)) {
                self.changed(error->message);
                return;
            }

            self.changed(juce::String::fromUTF8("템플릿 저장 완료 · ")
                + storage::juceFile(std::get<std::filesystem::path>(packed)).getFullPathName());
            if (onPacked) onPacked();
        });
    });
}

void DesktopController::createProjectFromTemplate(const juce::File& source, const juce::File& destination, TemplateOpen mode)
{
    if (busy() || inputActive() || recoveryWriting_ || hasPendingMidiBackup() || editingLocked()) return;
    if (!applyPluginParameterEdits()) return;
    if (!canCloseWithoutSaving()) {
        changed(juce::String::fromUTF8("현재 프로젝트를 저장한 뒤 템플릿에서 새 프로젝트를 만들어주세요."));
        return;
    }

    const auto dispatch = snapshot();
    busy_ = true;
    changed(juce::String::fromUTF8("템플릿에서 새 프로젝트를 만드는 중…"));
    io_.addJob([owner = std::weak_ptr(completion_), source, destination, dispatch, lifetime = cancelled_, mode] {
        const auto copy = [&]() -> storage::StoreResult<std::filesystem::path> {
            storage::ProjectStore templateStore(storage::filePath(source));
            const auto stored = templateStore.load();
            if (const auto* error = std::get_if<storage::StoreError>(&stored)) return *error;

            const auto& project = std::get<storage::StoredProject>(stored);
            return templateStore.pack(storage::filePath(destination), project.documentHash, [lifetime] { return lifetime->load(); },
                storage::ProjectIdentity { newId(), project.project.name });
        }();
        post(owner, [copy, destination, dispatch, mode](DesktopController& self) {
            self.busy_ = false;
            if (const auto* error = std::get_if<storage::StoreError>(&copy)) {
                self.changed(error->message);
                return;
            }
            const auto current = self.snapshot();
            if (dispatch.generation != current.generation || dispatch.revision != current.revision || !self.canCloseWithoutSaving()) {
                self.changed(juce::String::fromUTF8("템플릿 복제 완료 · ") + destination.getFullPathName());
                return;
            }

            self.openProjectFolder(destination, mode);
        });
    });
}

void DesktopController::updateUnusedMedia(UnusedMediaAction action, std::string hash,
    std::function<void(storage::StoreResult<std::vector<storage::ArchivedAudio>>)> completion)
{
    if (busy() || inputActive() || editingLocked()) {
        completion(storage::StoreError { "busy", "진행 중인 작업을 완료한 뒤 미디어 패널을 다시 열어주세요.", {} });
        return;
    }

    auto protectedHashes = action == UnusedMediaAction::quarantine
        ? session_->editor().referencedContent() : std::set<std::string> {};
    busy_ = true;
    mediaMoving_ = action != UnusedMediaAction::list;
    changed(juce::String::fromUTF8("미디어 보관함 확인 중…"));
    io_.addJob([owner = std::weak_ptr(completion_), store = store_, root = storage::filePath(folder_),
        action, hash = std::move(hash), protectedHashes = std::move(protectedHashes), completion = std::move(completion)]() mutable {
        juce::String message;
        if (action == UnusedMediaAction::quarantine) {
            auto moved = store->quarantineUnusedAudio(std::move(protectedHashes),
                [&] { return version::GitRepository(root).trackedAudio(); });
            if (const auto* error = std::get_if<storage::StoreError>(&moved)) message = juce::String::fromUTF8(error->message.c_str());
            else message = juce::String(std::get<storage::CacheCollection>(moved).files) + juce::String::fromUTF8("개 WAV를 보관했습니다.");
        } else if (action == UnusedMediaAction::restore) {
            auto restored = store->restoreArchivedAudio(hash);
            if (const auto* error = std::get_if<storage::StoreError>(&restored)) message = juce::String::fromUTF8(error->message.c_str());
            else message = juce::String::fromUTF8("WAV를 assets 폴더로 복원했습니다.");
        }

        auto listing = store->archivedAudio();
        post(owner, [completion = std::move(completion), listing = std::move(listing), message](DesktopController& self) mutable {
            self.busy_ = false;
            self.mediaMoving_ = false;
            self.changed(message.isNotEmpty() ? message : juce::String::fromUTF8("미디어 보관함을 열었습니다."));
            completion(std::move(listing));
        });
    });
}

void DesktopController::playPause()
{
    stopPreview();
    if (rendering_ || versionWriting_) return;
    if (automationRecording()) { finishAutomationRecording(); return; }
    if (playbackRequest_) { stop(); return; }
    if (inputActive()) { stopInput(); return; }
    if (playing()) { stop(); return; }
    if (!ensureAudioOutput()) return;
    const auto source = snapshot();
    const auto request = newId(); playbackRequest_ = request;
    runtime().edit().getTransport().ensureContextAllocated();
    changed(juce::String::fromUTF8("재생 준비 중…"));
    // Context construction posts input-instance/graph updates. Complete those
    // messages before starting, using the same ordering as the recording paths.
    post(completion_, [request, source](DesktopController& self) {
        if (self.playbackRequest_ != request) return;
        self.playbackRequest_.reset();
        if (self.busy_ || self.inputActive()) { self.changed(self.status_); return; }
        const auto current = self.snapshot();
        if (current.generation != source.generation || current.revision != source.revision) {
            self.changed(juce::String::fromUTF8("준비 중 편집이 바뀌었습니다. 재생을 다시 눌러주세요.")); return;
        }
        engine::flushDeviceUpdates(*self.engine_);
        self.runtime().edit().dispatchPendingUpdatesSynchronously();
        auto& transport = self.runtime().edit().getTransport();
        self.applyPlaybackLoop();
        self.applyMetronome();
        if (transport.looping) {
            const auto range = transport.getLoopRange();
            if (!range.contains(transport.getPosition())) transport.setPosition(range.getStart());
        }
        transport.play(false);
        self.changed(transport.isPlaying() ? juce::String::fromUTF8("재생 중")
            : juce::String::fromUTF8("재생을 시작하지 못했습니다. 출력 장치 상태를 확인해주세요."));
    });
}

bool DesktopController::ensureAudioOutput()
{
    if (!devicesReady_) {
        auto& devices = engine_->getDeviceManager();
        devices.initialise(0, 2);
        auto& manager = devices.deviceManager;
        auto setup = manager.getAudioDeviceSetup();
        setup.inputDeviceName = {}; setup.inputChannels.clear(); setup.useDefaultInputChannels = false;
        if (const auto error = manager.setAudioDeviceSetup(setup, false); error.isNotEmpty()) { changed(error); return false; }
        if (!manager.getCurrentAudioDevice() || manager.getCurrentAudioDevice()->getActiveOutputChannels().isZero()) {
            changed(juce::String::fromUTF8("오디오 출력 장치를 열 수 없습니다.")); return false;
        }
        engine::flushDeviceUpdates(*engine_);
        devicesReady_ = true;
    }
    return true;
}

void DesktopController::stop()
{
    stopPreview();
    playbackRequest_.reset();
    if (automationRecording()) { finishAutomationRecording(); return; }
    if (inputActive()) { stopInput(); return; }
    automationArm_.reset();
    runtime().stop(); changed(juce::String::fromUTF8("정지됨"));
}
void DesktopController::seek(double seconds)
{
    if (!automationRecording() && !inputActive() && std::isfinite(seconds)) runtime().edit().getTransport().setPosition(tracktion::TimePosition::fromSeconds(juce::jlimit(0.0, 86400.0, seconds)));
}

std::vector<AudioDeviceChoices> DesktopController::audioDeviceChoices() const
{
    juce::OwnedArray<juce::AudioIODeviceType> types;
    engine_->getDeviceManager().deviceManager.createAudioDeviceTypes(types);
    std::vector<AudioDeviceChoices> choices;
    for (auto* type : types) {
        type->scanForDevices();
        choices.push_back({ type->getTypeName(), type->getDeviceNames(true), type->getDeviceNames(false) });
    }
    return choices;
}

bool DesktopController::renameTrack(const model::Id& id, juce::String name, const model::ProjectSnapshot& expected)
{
    const auto current = snapshot();
    const auto found = current.project->tracks.find(id);
    if (current.generation != expected.generation || current.revision != expected.revision || found == current.project->tracks.end()) {
        changed(juce::String::fromUTF8("프로젝트가 바뀌었습니다. 트랙을 다시 선택해주세요."));
        return false;
    }
    name = name.trim();
    if (name.isEmpty()) {
        changed(juce::String::fromUTF8("트랙 이름을 입력해주세요."));
        return false;
    }

    auto track = found->second;
    track.name = name.toStdString();
    return execute(model::Apply { { model::Put<model::Track> { id, std::move(track), model::PutMode::replace } } });
}

bool DesktopController::moveTrack(const model::Id& id, std::size_t destination, const model::ProjectSnapshot& expected)
{
    const auto current = snapshot();
    auto order = current.project->trackOrder;
    const auto found = std::find(order.begin(), order.end(), id);
    if (current.generation != expected.generation || current.revision != expected.revision
        || found == order.end() || destination >= order.size()) {
        changed(juce::String::fromUTF8("트랙 위치를 확인하고 다시 시도해주세요."));
        return false;
    }

    // Tracks without a stored colour take it from their position. Pin those colours so moving does not repaint them.
    std::vector<model::Command> commands;
    for (std::size_t index = 0; index < order.size(); ++index) {
        auto track = current.project->tracks.at(order[index]);
        if (track.colour) continue;
        track.colour = static_cast<int>(index % static_cast<std::size_t>(model::trackColourCount));
        commands.push_back(model::Put<model::Track> { order[index], std::move(track), model::PutMode::replace });
    }
    order.erase(found);
    order.insert(order.begin() + static_cast<std::ptrdiff_t>(destination), id);
    commands.push_back(model::SetTrackOrder { std::move(order) });
    return execute(model::Apply { std::move(commands) });
}

void DesktopController::addAudioTrack()
{
    const auto current = snapshot();
    auto order = current.project->trackOrder;
    const auto id = newId(); order.push_back(id);
    model::Track track; track.name = "Audio " + std::to_string(order.size());
    model::Route route; route.sourceTrackId = id;
    execute(model::Apply { { model::Put<model::Track> { id, track }, model::Put<model::Route> { newId(), route }, model::SetTrackOrder { order } } });
}

void DesktopController::startInput(engine::AudioDeviceConfiguration configuration, std::vector<model::Id> targets,
    bool record, bool monitor, std::optional<RecordingMidiInput> midi)
{
    if (!applyPluginParameterEdits()) return;

    if (editingLocked()) { changed(juce::String::fromUTF8("진행 중인 작업을 마치거나 읽기 전용 청취를 종료해주세요.")); return; }
    if (busy() || inputActive()) return;
    if (const auto valid = engine::validateAudioDeviceConfiguration(configuration); valid.failed()) { changed(valid.getErrorMessage()); return; }
    const auto current = snapshot();
    const auto validTrack = [&](const model::Id& id) {
        const auto found = current.project->tracks.find(id);
        return found != current.project->tracks.end() && found->second.kind == model::TrackKind::audio
            && found->second.enabled && !found->second.frozen;
    };
    const std::set<model::Id> distinct(targets.begin(), targets.end());
    if (targets.empty() || distinct.size() != targets.size() || !std::ranges::all_of(targets, validTrack)) {
        changed(juce::String::fromUTF8("활성 오디오 트랙을 녹음 대상으로 지정해주세요."));
        return;
    }
    if ((targets.size() == 1 && configuration.channels > 2)
        || (targets.size() > 1 && (!record || targets.size() != static_cast<std::size_t>(configuration.channels)))) {
        changed(juce::String::fromUTF8("준비한 트랙마다 모노 입력 채널 하나가 필요합니다."));
        return;
    }
    if (midi) {
        const auto target = current.project->tracks.find(midi->track);
        if (!record || midi->device.isEmpty() || target == current.project->tracks.end() || target->second.kind != model::TrackKind::midi
            || !target->second.enabled || target->second.frozen || !hasTrackInstrument(midi->track, current)) {
            changed(juce::String::fromUTF8("동시 녹음에는 MIDI 입력 장치와 악기를 연결한 활성 MIDI 트랙이 필요합니다."));
            return;
        }
        if (hasPendingMidiBackup()) {
            changed(juce::String::fromUTF8("보존 중인 MIDI 원본을 먼저 내보내주세요."));
            return;
        }
    }
    if (juce::RuntimePermissions::isRequired(juce::RuntimePermissions::recordAudio)
        && !juce::RuntimePermissions::isGranted(juce::RuntimePermissions::recordAudio)) {
        busy_ = true; changed(juce::String::fromUTF8("마이크 사용 권한을 기다리는 중…"));
        juce::RuntimePermissions::request(juce::RuntimePermissions::recordAudio,
            [targetOwner = std::weak_ptr(completion_), configuration, targets, current, record, monitor, midi](bool granted) {
                post(targetOwner, [configuration, targets, current, record, monitor, granted, midi](DesktopController& self) {
                    self.busy_ = false;
                    if (!granted) { self.changed(juce::String::fromUTF8("마이크 권한을 허용해야 입력을 사용할 수 있습니다.")); return; }
                    if (self.snapshot().generation != current.generation || self.snapshot().revision != current.revision) {
                        self.changed(juce::String::fromUTF8("권한 확인 중 프로젝트가 바뀌었습니다. 다시 시작해주세요.")); return;
                    }
                    self.startPermittedInput(configuration, targets, record, monitor, midi);
                });
            });
        return;
    }
    startPermittedInput(configuration, targets, record, monitor, midi);
}

void DesktopController::startPermittedInput(const engine::AudioDeviceConfiguration& configuration,
    const std::vector<model::Id>& targets, bool record, bool monitor, const std::optional<RecordingMidiInput>& midi)
{
    stopPreview();
    const auto source = snapshot();
    const auto punch = record ? punchRange() : std::nullopt;
    const auto loop = record ? playbackLoop() : std::nullopt;
    std::optional<tracktion::TimeRange> cycle;
    auto startSeconds = positionSeconds();
    if (loop && loop->enabled) {
        const auto begin = model::secondsAtTicks(*source.project, loop->begin);
        const auto end = model::secondsAtTicks(*source.project, loop->end);
        if (end - begin < engine::minCycleRecordingSeconds) {
            changed(juce::String::fromUTF8("루프 녹음 구간은 2초 이상이어야 합니다."));
            return;
        }

        startSeconds = begin;
        cycle = tracktion::TimeRange { tracktion::TimePosition::fromSeconds(begin), tracktion::TimePosition::fromSeconds(end) };
    } else if (punch) {
        const auto playhead = model::ticksAtSeconds(*source.project, startSeconds);
        const auto start = playhead ? std::min(*playhead, punch->begin) : punch->begin;
        startSeconds = model::secondsAtTicks(*source.project, start);
    }
    const auto startTicks = model::ticksAtSeconds(*source.project, startSeconds);
    if (!startTicks) { changed(juce::String::fromUTF8("녹음 시작 위치가 유효하지 않습니다.")); return; }
    runtime().stop();
    const auto configured = engine::configureAudioInput(*engine_, configuration);
    if (configured.failed()) { const auto closeError = closeInputDevice(); changed(configured.getErrorMessage() + " " + closeError); return; }
    devicesReady_ = true;
    runtime().edit().getTransport().setPosition(tracktion::TimePosition::fromSeconds(startSeconds));
    recordingFolder_ = folder_.getChildFile(".local/recordings").getChildFile(juce::Uuid().toString());
    if (record) {
        if (const auto directory = recordingFolder_.createDirectory(); directory.failed()) {
            const auto closeError = closeInputDevice(); changed(directory.getErrorMessage() + " " + closeError); return;
        }
        auto metadata = juce::DynamicObject::Ptr(new juce::DynamicObject());
        metadata->setProperty("projectId", juce::String(snapshot().project->id));
        if (targets.size() == 1) metadata->setProperty("trackId", juce::String(targets.front()));
        juce::Array<juce::var> channels;
        for (std::size_t index = 0; index < targets.size(); ++index) {
            auto binding = juce::DynamicObject::Ptr(new juce::DynamicObject());
            binding->setProperty("trackId", juce::String(targets[index]));
            binding->setProperty("firstInputChannel", static_cast<int>(index + 1));
            binding->setProperty("channels", targets.size() == 1 ? configuration.channels : 1);
            channels.add(juce::var(binding.get()));
        }
        metadata->setProperty("targets", std::move(channels));
        metadata->setProperty("positionTicks", static_cast<juce::int64>(startTicks->value));
        metadata->setProperty("sampleRateHz", configuration.sampleRate);
        metadata->setProperty("input", configuration.input); metadata->setProperty("output", configuration.output);
        metadata->setProperty("manualAdjustmentMs", configuration.manualAdjustmentMs);
        if (punch) {
            metadata->setProperty("punchBeginTicks", static_cast<juce::int64>(punch->begin.value));
            metadata->setProperty("punchEndTicks", static_cast<juce::int64>(punch->end.value));
        }
        if (cycle) {
            metadata->setProperty("cycleBeginTicks", static_cast<juce::int64>(loop->begin.value));
            metadata->setProperty("cycleEndTicks", static_cast<juce::int64>(loop->end.value));
        }
        if (!recordingFolder_.getChildFile("recording.json").replaceWithText(juce::JSON::toString(juce::var(metadata.get())))) {
            const auto closeError = closeInputDevice(); changed(juce::String::fromUTF8("녹음 복구 정보를 기록하지 못했습니다. ") + closeError); return;
        }
    }
    applyMetronome();
    const auto stopAt = punch && !cycle ? std::optional(model::secondsAtTicks(*source.project, punch->end)) : std::nullopt;
    std::function<juce::Result()> attachMidi;
    if (midi) {
        attachMidi = [this, &source, &midi, cycle] {
            return midiRecorder_->attachToRecording(runtime().edit(), source, midi->device, midi->track, cycle,
                [this] { recorder_->stop(); });
        };
    }
    const auto started = recorder_->start(runtime().edit(), targets, recordingFolder_, configuration, record, monitor, countIn_,
        stopAt, cycle, std::move(attachMidi));
    if (started.failed()) {
        if (midi) midiRecorder_->detach();
        recorder_->detach();
        const auto closeError = closeInputDevice();
        applyPlaybackLoop();
        changed(started.getErrorMessage() + " " + closeError);
        return;
    }
    if (midi) mixedInput_.emplace();

    monitoringTracks_.clear();
    if (monitor) monitoringTracks_.insert(targets.begin(), targets.end());
    if (midi) monitoringTracks_.insert(midi->track);
    if (record) {
        recordingSource_ = source;
        recordingTargets_ = targets;
    }
    recordingPunch_ = punch;
    recordingCycle_ = cycle
        ? std::optional(CycleCapture { { loop->begin, loop->end }, recordingFolder_.getFileName().toStdString() })
        : std::nullopt;
    if (midi) {
        changed(juce::String::fromUTF8("오디오·MIDI 동시 녹음 중 · 정지하면 두 입력을 함께 등록합니다."));
        return;
    }
    if (recordingCycle_) {
        changed(juce::String::fromUTF8(punch ? "루프·펀치 녹음 중 · 패스마다 테이크를 쌓습니다."
                                           : "루프 녹음 중 · 패스마다 테이크를 쌓습니다."));
        return;
    }
    if (record && targets.size() > 1) {
        changed(juce::String(targets.size()) + juce::String::fromUTF8("개 오디오 트랙 동시 녹음 중"));
        return;
    }
    changed(punch ? juce::String::fromUTF8("오디오 펀치 녹음 · 구간 끝에서 자동 정지합니다.")
        : record ? juce::String::fromUTF8("녹음 중 · 정지하면 원본 자산으로 등록합니다.") : juce::String::fromUTF8("입력 모니터링 중 · 편집하려면 입력을 정지하세요."));
}

juce::String DesktopController::closeInputDevice()
{
    auto& manager = engine_->getDeviceManager().deviceManager;
    if (!manager.getCurrentAudioDevice()) { devicesReady_ = false; return {}; }
    auto setup = manager.getAudioDeviceSetup();
    setup.inputDeviceName = {}; setup.inputChannels.clear(); setup.useDefaultInputChannels = false;
    const auto error = manager.setAudioDeviceSetup(setup, false);
    engine_->getDeviceManager().dispatchPendingUpdates();
    devicesReady_ = manager.getCurrentAudioDevice() != nullptr;
    return error;
}

void DesktopController::stopInput()
{
    if (recorder_->active()) recorder_->stop();
    else if (midiRecorder_->active()) midiRecorder_->stop();
    else return;

    changed(juce::String::fromUTF8("입력 정지·녹음 파일 완료 중…"));
}

void DesktopController::finishInput(engine::AudioRecordingResult recording)
{
    if (!mixedInput_) {
        finalizeAudioInput(std::move(recording), {});
        return;
    }

    mixedInput_->audio = std::move(recording);
    finishMixedInput();
}

void DesktopController::finishMixedInput()
{
    if (!mixedInput_->audio || !mixedInput_->midi) return;

    auto capture = std::exchange(mixedInput_, {});
    midiRecorder_->detach();
    keyboardNotes_.fill(0);
    finalizeAudioInput(std::move(*capture->audio), std::move(capture->midi));
}

void DesktopController::finalizeAudioInput(engine::AudioRecordingResult recording, std::optional<engine::MidiRecordingResult> midi)
{
    monitoringTracks_.clear();
    recorder_->detach();
    const auto targets = std::exchange(recordingTargets_, {});
    const AudioCaptureOptions options { std::exchange(recordingPunch_, {}), std::exchange(recordingCycle_, {}) };
    const auto closeError = closeInputDevice();
    applyPlaybackLoop();
    if (midi) midiBackups_ = std::move(midi->backups);

    const auto reject = [&](const juce::String& message) {
        recordingSource_.reset();
        changed(message + juce::String::fromUTF8(" · 원본 폴더: ") + recordingFolder_.getFullPathName() + " " + closeError);
        if (midi && !midiBackups_.empty()) exportMidiBackups(folder_.getChildFile(".local/midi"));
    };

    if (!recordingSource_) { changed(juce::String::fromUTF8("입력 모니터링 정지됨 ") + recording.warning + " " + closeError); return; }
    if (midi && (midi->error || midi->interrupted || recording.fault != engine::RecordingFault::none)) {
        reject(juce::String::fromUTF8("오디오·MIDI 동시 녹음을 등록하지 못했습니다. ")
            + recording.warning + (midi->error ? juce::String::fromUTF8(midi->error->message.c_str()) : juce::String {}));
        return;
    }
    if (recording.fault == engine::RecordingFault::pluginLatencyChanged
        || ((options.punch || options.cycle) && recording.fault != engine::RecordingFault::none)) {
        recordingSource_.reset(); changed(recording.warning + juce::String::fromUTF8(" · 원본 폴더: ") + recordingFolder_.getFullPathName()); return;
    }
    if (targets.size() > 1) {
        std::set<model::Id> completed;
        for (const auto& take : recording.takes) completed.insert(take.trackId);
        if (recording.fault != engine::RecordingFault::none || completed != std::set<model::Id>(targets.begin(), targets.end())) {
            reject(juce::String::fromUTF8("동시 녹음을 등록하지 못했습니다. 트랙별 원본을 보존했습니다. ") + recording.warning);
            return;
        }
    }
    if (recording.takes.empty()) {
        reject(juce::String::fromUTF8("등록할 녹음이 없습니다. ") + recording.warning);
        return;
    }

    const auto source = *recordingSource_;
    ImportedRecording recordedMidi;
    if (midi) {
        const auto cycle = options.cycle
            ? std::optional(model::TakeRange { options.cycle->range.begin, options.cycle->range.end })
            : std::nullopt;
        auto planned = planRecordedMidi(source, std::move(midi->commands), {}, options.punch, cycle);
        if (const auto* error = std::get_if<storage::StoreError>(&planned)) {
            reject(juce::String::fromUTF8(error->message.c_str()));
            return;
        }

        recordedMidi = std::get<ImportedRecording>(std::move(planned));
    }
    busy_ = true;
    changed(juce::String::fromUTF8("완료된 녹음 자산을 저장하는 중…"));
    const auto store = store_;
    const auto scratch = folder_.getChildFile(".local/import");
    const auto cancel = cancelled_;
    io_.addJob([owner = std::weak_ptr(completion_), source, store, scratch, cancel, recording, closeError, options,
        recordedMidi = std::move(recordedMidi), mixed = midi.has_value()]() mutable {
        auto imported = importRecordingTakes(recording.takes, source, scratch, *store, [cancel] { return cancel->load(); }, options);
        if (auto* capture = std::get_if<ImportedRecording>(&imported)) {
            for (auto& command : recordedMidi.edit.commands) capture->edit.commands.push_back(std::move(command));
            for (auto& selection : recordedMidi.selections) capture->selections.push_back(std::move(selection));
        }
        post(owner, [result = std::move(imported), source, warning = recording.warning, closeError, options, mixed](DesktopController& self) {
            self.busy_ = false;
            self.recordingSource_.reset();
            const auto current = self.snapshot();
            if (current.generation != source.generation || current.revision != source.revision) {
                self.changed(juce::String::fromUTF8("녹음 중 프로젝트가 바뀌어 파일만 보존했습니다."));
            } else if (const auto* error = std::get_if<storage::StoreError>(&result)) {
                self.changed(juce::String(error->message) + juce::String::fromUTF8(" · 원본 폴더: ") + self.recordingFolder_.getFullPathName());
            } else {
                auto& capture = std::get<ImportedRecording>(result);
                if (self.execute(std::move(capture.edit))) {
                    if (self.onTakesCommitted) self.onTakesCommitted(capture.selections);
                    const auto message = juce::String::fromUTF8(mixed ? "오디오·MIDI 녹음 등록 완료 · Undo 한 번으로 복원 "
                        : options.cycle ? "루프 녹음 등록 완료 · Undo 한 번으로 복원 "
                        : options.punch ? "펀치 녹음 등록 완료 · Undo 한 번으로 복원 " : "녹음 등록 완료 · Undo 한 번으로 복원 ");
                    self.changed(message + warning + " " + closeError);
                }
            }
            if (mixed && !self.midiBackups_.empty()) self.exportMidiBackups(self.folder_.getChildFile(".local/midi"));
        });
    });
}

}
