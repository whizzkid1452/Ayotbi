#include "DesktopController.h"

#include <cmath>

namespace ayotbi::desktop {
namespace te = tracktion::engine;
namespace model = project;
namespace {

class DesktopBehaviour final : public te::EngineBehaviour {
public:
    bool autoInitialiseDeviceManager() override { return false; }
    bool shouldOpenAudioInputByDefault() override { return false; }
};

class DesktopStorage final : public te::PropertyStorage {
public:
    explicit DesktopStorage(juce::File folder) : PropertyStorage("Ayotbi"), folder_(std::move(folder)) {}
    juce::File getAppCacheFolder() override { return folder_.getChildFile("cache"); }
    juce::File getAppPrefsFolder() override { return folder_.getChildFile("preferences"); }
private:
    juce::File folder_;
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

DesktopController::DesktopController(juce::File folder)
    : folder_(std::move(folder)), store_(std::make_shared<storage::ProjectStore>(folder_.getFullPathName().toStdString())),
      completion_(std::make_shared<Completion>(Completion { this }))
{
    engine_ = std::make_unique<te::Engine>(std::make_unique<DesktopStorage>(folder_.getChildFile(".local/engine")),
        nullptr, std::make_unique<DesktopBehaviour>());
    session_ = std::make_unique<session::ProjectSession>(newProject(), newId(), [this](const model::ProjectSnapshot& snapshot)
        -> storage::StoreResult<std::unique_ptr<session::ProjectRuntime>> {
        try {
            return std::unique_ptr<session::ProjectRuntime>(std::make_unique<engine::TracktionProjectRuntime>(*engine_, snapshot, *store_, plugins_));
        } catch (const std::exception& error) { return storage::StoreError { "engine_prepare", error.what(), {} }; }
    });
}

DesktopController::~DesktopController()
{
    cancelled_->store(true);
    completion_->owner = nullptr;
    io_.removeAllJobs(true, -1);
    session_.reset();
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
bool DesktopController::dirty() const { return !saved_ || !saved_->matches(snapshot()); }
bool DesktopController::playing() const { return runtime().edit().getTransport().isPlaying(); }
bool DesktopController::audioDeviceOpen() const { return engine_->getDeviceManager().deviceManager.getCurrentAudioDevice() != nullptr; }
double DesktopController::positionSeconds() const { return runtime().edit().getTransport().getPosition().inSeconds(); }
bool DesktopController::canUndo() const { return session_->editor().canUndo(); }
bool DesktopController::canRedo() const { return session_->editor().canRedo(); }
void DesktopController::changed(juce::String status) { status_ = std::move(status); if (onChange) onChange(); }

bool DesktopController::execute(model::EditAction action)
{
    const auto current = snapshot();
    const auto position = positionSeconds();
    const bool wasPlaying = playing();
    const auto result = session_->execute({ newId(), current.generation, current.revision, std::move(action) });
    if (!result.accepted) {
        changed(result.errors.empty() ? juce::String::fromUTF8("편집 실패") : juce::String(result.errors.front().message));
        return false;
    }
    seek(position);
    if (wasPlaying && !playing()) runtime().edit().getTransport().play(false);
    changed(juce::String::fromUTF8("편집 반영됨"));
    return true;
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

void DesktopController::addImported(const std::vector<ImportedAudio>& audio)
{
    auto order = snapshot().project->trackOrder;
    model::Apply apply;
    std::set<std::string> added;
    for (std::size_t index = 0; index < audio.size(); ++index) {
        const auto& source = audio[index];
        const auto trackId = newId();
        model::Track track; track.name = source.name;
        apply.commands.push_back(model::Put<model::Track> { trackId, track });
        apply.commands.push_back(model::Put<model::Route> { newId(), model::Route { trackId } });
        order.push_back(trackId);
        if (!snapshot().project->assets.contains(source.hash) && added.insert(source.hash).second)
            apply.commands.push_back(model::Put<model::AudioAsset> { source.hash, source.asset });
        model::AudioClip clip;
        clip.trackId = trackId; clip.assetHash = source.hash; clip.sourceLength = source.asset.length;
        clip.position.value = static_cast<std::int64_t>(index) * snapshot().project->ticksPerQuarter * 2;
        apply.commands.push_back(model::Put<model::AudioClip> { newId(), clip });
    }
    apply.commands.push_back(model::SetTrackOrder { order });
    if (execute(std::move(apply))) changed(juce::String::fromUTF8("가져오기 완료 · 원본 샘플레이트 유지"));
}

void DesktopController::importFile(const juce::File& file)
{
    if (busy_) return;
    busy_ = true;
    changed(juce::String::fromUTF8("오디오 변환·저장 중…"));
    const auto generation = snapshot().generation;
    const auto store = store_;
    const auto scratch = folder_.getChildFile(".local/import");
    const auto cancel = cancelled_;
    io_.addJob([target = std::weak_ptr(completion_), store, scratch, file, generation, cancel] {
        auto imported = importAudio(file, scratch, *store, [cancel] { return cancel->load(); });
        post(target, [result = std::move(imported), generation](DesktopController& self) {
            self.busy_ = false;
            if (self.snapshot().generation != generation) { self.changed(juce::String::fromUTF8("이전 프로젝트의 가져오기를 무시했습니다.")); return; }
            if (const auto* error = std::get_if<storage::StoreError>(&result)) { self.changed(error->message); return; }
            self.addImported({ std::get<ImportedAudio>(result) });
        });
    });
}

void DesktopController::createDemo()
{
    if (busy_ || !snapshot().project->tracks.empty()) return;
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

void DesktopController::save()
{
    if (busy_) return;
    stop();
    auto captured = storage::captureProjectSnapshot(session_->editor(), runtime().pluginSnapshots());
    if (const auto* error = std::get_if<storage::StoreError>(&captured)) { changed(error->message); return; }
    busy_ = true;
    changed(juce::String::fromUTF8("프로젝트 저장 중…"));
    const auto store = store_;
    const auto dispatch = snapshot();
    const auto expected = documentHash_;
    io_.addJob([target = std::weak_ptr(completion_), store, dispatch, expected,
        capture = std::get<storage::CapturedProjectSnapshot>(std::move(captured))] {
        auto written = storage::saveProjectSnapshot(capture, dispatch, *store, expected);
        post(target, [result = std::move(written), generation = dispatch.generation](DesktopController& self) {
            self.busy_ = false;
            if (self.snapshot().generation != generation) { self.changed(juce::String::fromUTF8("이전 프로젝트 저장 완료")); return; }
            if (const auto* error = std::get_if<storage::StoreError>(&result)) { self.changed(error->message); return; }
            self.saved_ = std::get<storage::SavedProjectSnapshot>(result);
            self.documentHash_ = self.saved_->documentHash;
            self.changed(self.dirty() ? juce::String::fromUTF8("이전 편집까지 저장됨 · 추가 변경 있음") : juce::String::fromUTF8("프로젝트 저장 완료"));
        });
    });
}

void DesktopController::open(const juce::File& folder)
{
    if (busy_) return;
    if (dirty() && snapshot().revision != 0) { changed(juce::String::fromUTF8("현재 프로젝트를 먼저 저장한 뒤 열어주세요.")); return; }
    busy_ = true;
    changed(juce::String::fromUTF8("프로젝트 읽는 중…"));
    const auto dispatch = snapshot();
    auto store = std::make_shared<storage::ProjectStore>(folder.getFullPathName().toStdString());
    io_.addJob([target = std::weak_ptr(completion_), store, folder, dispatch] {
        auto loadedProject = store->load();
        post(target, [result = std::move(loadedProject), store, folder, dispatch](DesktopController& self) {
            self.busy_ = false;
            const auto current = self.snapshot();
            if (current.generation != dispatch.generation || current.revision != dispatch.revision) {
                self.changed(juce::String::fromUTF8("읽는 동안 편집이 변경되어 프로젝트 열기를 취소했습니다.")); return;
            }
            if (const auto* error = std::get_if<storage::StoreError>(&result)) { self.changed(error->message); return; }
            const auto previous = self.store_;
            self.store_ = store;
            auto& loaded = std::get<storage::StoredProject>(result);
            auto opened = self.session_->open(std::move(loaded.project), newId());
            if (const auto* error = std::get_if<storage::StoreError>(&opened)) {
                self.store_ = previous; self.changed(error->message); return;
            }
            self.folder_ = folder;
            self.documentHash_ = loaded.documentHash;
            self.saved_ = storage::SavedProjectSnapshot { loaded.documentHash, self.snapshot() };
            self.changed(loaded.recovered ? juce::String::fromUTF8("이전 정상 저장에서 복구했습니다.") : juce::String::fromUTF8("프로젝트 열기 완료"));
        });
    });
}

void DesktopController::playPause()
{
    if (playing()) { stop(); return; }
    if (!devicesReady_) {
        auto& devices = engine_->getDeviceManager();
        devices.initialise(0, 2);
        auto& manager = devices.deviceManager;
        auto setup = manager.getAudioDeviceSetup();
        setup.inputDeviceName = {}; setup.inputChannels.clear(); setup.useDefaultInputChannels = false;
        if (const auto error = manager.setAudioDeviceSetup(setup, false); error.isNotEmpty()) { changed(error); return; }
        if (!manager.getCurrentAudioDevice() || manager.getCurrentAudioDevice()->getActiveOutputChannels().isZero()) {
            changed(juce::String::fromUTF8("오디오 출력 장치를 열 수 없습니다.")); return;
        }
        devices.dispatchPendingUpdates();
        devicesReady_ = true;
    }
    runtime().edit().getTransport().play(false);
    changed(juce::String::fromUTF8("재생 중"));
}

void DesktopController::stop() { runtime().stop(); changed(juce::String::fromUTF8("정지됨")); }
void DesktopController::seek(double seconds)
{
    if (std::isfinite(seconds)) runtime().edit().getTransport().setPosition(tracktion::TimePosition::fromSeconds(juce::jlimit(0.0, 86400.0, seconds)));
}

}
