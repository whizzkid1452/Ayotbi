#include "AudioRecording.h"
#include "DeviceUpdates.h"

#include <cmath>

namespace ayotbi::engine {
namespace te = tracktion::engine;

RecordingDiagnostics::RecordingDiagnostics() : previous_(juce::Logger::getCurrentLogger()) { juce::Logger::setCurrentLogger(this); }
RecordingDiagnostics::~RecordingDiagnostics() { juce::Logger::setCurrentLogger(previous_); }
void RecordingDiagnostics::clear() { fault_.store(RecordingFault::none); }
void RecordingDiagnostics::report(RecordingFault fault)
{
    auto expected = RecordingFault::none;
    fault_.compare_exchange_strong(expected, fault);
}
RecordingFault RecordingDiagnostics::fault() const { return fault_.load(); }
void RecordingDiagnostics::logMessage(const juce::String& message)
{
    if (message.contains("Audio recording can't keep up!")) report(RecordingFault::writeBacklog);
    if (message.contains("Audio recording failed to write to disk!")) report(RecordingFault::diskWrite);
    juce::Logger::outputDebugString(message);
}

juce::Result validateAudioDeviceConfiguration(const AudioDeviceConfiguration& configuration)
{
    if (configuration.type.isEmpty() || configuration.input.isEmpty() || configuration.output.isEmpty()
        || (configuration.channels != 1 && configuration.channels != 2)
        || (configuration.sampleRate != 44100 && configuration.sampleRate != 48000 && configuration.sampleRate != 96000)
        || configuration.blockSize < 32 || configuration.blockSize > 2048
        || !std::isfinite(configuration.manualAdjustmentMs) || std::abs(configuration.manualAdjustmentMs) > 500)
        return juce::Result::fail(juce::String::fromUTF8("입출력 장치·샘플레이트·버퍼·보정값을 확인해주세요."));
    return juce::Result::ok();
}

juce::Result configureAudioInput(te::Engine& engine, const AudioDeviceConfiguration& configuration)
{
    if (const auto valid = validateAudioDeviceConfiguration(configuration); valid.failed()) return valid;
    auto& devices = engine.getDeviceManager();
    auto& manager = devices.deviceManager;
    if (!manager.getCurrentAudioDevice()) devices.initialise(0, 0);
    manager.setCurrentAudioDeviceType(configuration.type, false);
    juce::AudioDeviceManager::AudioDeviceSetup setup;
    setup.inputDeviceName = configuration.input; setup.outputDeviceName = configuration.output;
    setup.sampleRate = configuration.sampleRate; setup.bufferSize = configuration.blockSize;
    setup.useDefaultInputChannels = false; setup.useDefaultOutputChannels = false;
    setup.inputChannels.setRange(0, configuration.channels, true); setup.outputChannels.setRange(0, 2, true);
    if (const auto error = manager.setAudioDeviceSetup(setup, false); error.isNotEmpty()) return juce::Result::fail(error);
    auto* device = manager.getCurrentAudioDevice();
    if (!device || device->getActiveInputChannels().countNumberOfSetBits() != configuration.channels
        || device->getActiveOutputChannels().isZero() || std::abs(device->getCurrentSampleRate() - configuration.sampleRate) > 0.01
        || device->getCurrentBufferSizeSamples() != configuration.blockSize)
        return juce::Result::fail(juce::String::fromUTF8("장치가 요청한 입출력·샘플레이트·버퍼를 지원하지 않습니다."));
    devices.dispatchPendingUpdates();
    return juce::Result::ok();
}

AudioRecording::AudioRecording(te::Engine& engine, RecordingDiagnostics& diagnostics) : engine_(engine), diagnostics_(diagnostics) {}
AudioRecording::~AudioRecording() { onFinished = {}; detach(); }

juce::Result AudioRecording::start(te::Edit& edit, const project::Id& target, const juce::File& destination,
    const AudioDeviceConfiguration& configuration, bool record, bool monitor, RecordingCountIn countIn, std::optional<double> stopAtSeconds)
{
    if (active()) return juce::Result::fail(juce::String::fromUTF8("이미 입력 모니터링 또는 녹음 중입니다."));
    if (stopAtSeconds && (!record || !std::isfinite(*stopAtSeconds) || *stopAtSeconds > 86400
        || *stopAtSeconds <= edit.getTransport().getPosition().inSeconds()))
        return juce::Result::fail(juce::String::fromUTF8("펀치 종료 위치가 유효하지 않습니다."));

    auto& devices = engine_.getDeviceManager();
    flushDeviceUpdates(engine_);
    auto* device = devices.deviceManager.getCurrentAudioDevice();
    if (!device || device->getActiveInputChannels().isZero())
        return juce::Result::fail(juce::String::fromUTF8("활성 오디오 입력이 없습니다."));
    te::AudioTrack* track = nullptr;
    for (auto* candidate : te::getAudioTracks(edit))
        if (candidate->state.getProperty("ayotbiId").toString().toStdString() == target) track = candidate;
    if (!track) return juce::Result::fail(juce::String::fromUTF8("녹음할 오디오 트랙을 선택해주세요."));
    if (record) {
        if (const auto result = destination.createDirectory(); result.failed()) return result;
        const auto freeBytes = destination.getBytesFreeOnVolume();
        if (freeBytes < 256 * 1024 * 1024) return juce::Result::fail(juce::String::fromUTF8("녹음에는 여유 공간 256MiB 이상이 필요합니다."));
    }
    // Stereo pairing may rebuild the engine's device objects; refetch afterwards.
    if (auto inputs = devices.getWaveInputDevices(); !inputs.empty()) inputs.front()->setStereoPair(configuration.channels == 2);
    devices.dispatchPendingUpdates();
    te::WaveInputDevice* input = nullptr;
    for (auto* candidate : devices.getWaveInputDevices()) {
        candidate->setMonitorMode(te::InputDevice::MonitorMode::off);
        if (!input && candidate->isEnabled() && static_cast<int>(candidate->getChannels().size()) == configuration.channels
            && candidate->getChannels().front().indexInDevice == 0) input = candidate;
    }
    if (!input) return juce::Result::fail(juce::String::fromUTF8("선택한 입력 채널을 엔진에 연결할 수 없습니다."));
    inputId_ = input->getDeviceID();
    input->setBitDepth(24); input->setOutputFormat("WAV"); input->setInputGainDb(0);
    input->setRecordTriggerDb(-60); input->setMergeMode(te::WaveInputDevice::getMergeModes()[0]);
    input->setRecordAdjustmentMs(configuration.manualAdjustmentMs);
    if (record) input->setFilenameMask(destination.getChildFile("take_%take%").getFullPathName());
    input->setMonitorMode(monitor ? te::InputDevice::MonitorMode::on : te::InputDevice::MonitorMode::off);
    edit.setCountInMode(countInMode(countIn, record));
    auto& transport = edit.getTransport();
    transport.looping = false;
    transport.ensureContextAllocated();
    bool assigned = false;
    for (auto* instance : edit.getAllInputDevices()) {
        if (instance->getInputDevice().getDeviceType() != te::InputDevice::waveDevice) continue;
        for (auto* other : te::getAudioTracks(edit)) instance->setRecordingEnabled(other->itemID, false);
        if (instance->getInputDevice().getDeviceID() != inputId_) continue;
        const auto route = instance->setTarget(track->itemID, true, &edit.getUndoManager(), 0);
        if (!route.has_value()) return juce::Result::fail(route.error());
        instance->setRecordingEnabled(track->itemID, record);
        assigned = true;
    }
    if (!assigned) return juce::Result::fail(juce::String::fromUTF8("입력을 녹음 트랙으로 보낼 수 없습니다."));
    diagnostics_.clear(); latencyGuard_.reset(); edit_ = &edit; target_ = target; targetItem_ = track->itemID;
    recording_ = record; finished_ = false; captureStarted_ = false; stopRequested_ = false; pending_.reset();
    initialXruns_ = device->getXRunCount(); audioDeviceName_ = device->getName(); sampleRate_ = device->getCurrentSampleRate();
    stopAtSeconds_ = stopAtSeconds;
    startedMs_ = juce::Time::getMillisecondCounterHiRes();
    pendingStart_ = std::make_shared<PendingStart>(PendingStart { record });
    // InputDeviceInstance posts its routing/arming update before this message.
    // Start after that update, then synchronously consume its graph restart.
    // This is queue ordering, not a fixed delay or polling for readiness.
    juce::MessageManager::callAsync([weak = juce::WeakReference(this), request = pendingStart_] {
        if (!weak || !weak->edit_ || weak->pendingStart_ != request) return;
        weak->pendingStart_.reset();
        weak->edit_->dispatchPendingUpdatesSynchronously();
        auto& ready = weak->edit_->getTransport();
        ready.addListener(weak.get());
        if (request->record) ready.record(false); else ready.play(false);
        try { weak->latencyGuard_.arm(*weak->edit_); }
        catch (const std::exception&) { weak->latencyGuard_.invalidate(); weak->diagnostics_.report(RecordingFault::pluginLatencyChanged); weak->stop(); }
        weak->startTimerHz(10);
    });
    return juce::Result::ok();
}

void AudioRecording::stop()
{
    if (!edit_) return;
    stopRequested_ = true;
    if (pendingStart_) { pendingStart_.reset(); pending_ = AudioRecordingResult {}; startTimerHz(10); }
    edit_->getTransport().stop(false, false);
    if (!recording_) pending_ = AudioRecordingResult {};
}

void AudioRecording::detach()
{
    stopAtSeconds_.reset();
    stopTimer();
    pendingStart_.reset();
    latencyGuard_.reset();
    if (!edit_) return;
    edit_->getTransport().stop(false, false);
    edit_->getTransport().removeListener(this);
    for (auto& clip : captured_) clip->removeFromParent();
    captured_.clear();
    edit_ = nullptr; recording_ = false; pending_.reset();
    for (auto* input : engine_.getDeviceManager().getWaveInputDevices()) input->setMonitorMode(te::InputDevice::MonitorMode::off);
}

void AudioRecording::recordingAboutToStart(te::InputDeviceInstance& input, te::EditItemID target)
{
    if (edit_ && target == targetItem_ && input.getInputDevice().getDeviceID() == inputId_) captureStarted_ = true;
}

void AudioRecording::recordingFinished(te::InputDeviceInstance& input, te::EditItemID target,
    const juce::ReferenceCountedArray<te::Clip>& clips)
{
    if (!edit_ || finished_ || !captureStarted_ || target != targetItem_ || input.getInputDevice().getDeviceID() != inputId_) return;
    if (clips.isEmpty() && edit_->getTransport().isRecording()) { captureStarted_ = false; return; }
    AudioRecordingResult result;
    result.fault = diagnostics_.fault();
    if (!stopRequested_ && !edit_->getTransport().isRecording() && result.fault == RecordingFault::none) result.fault = RecordingFault::engineWarning;
    for (auto* clip : clips)
        if (const auto* wave = dynamic_cast<te::WaveAudioClip*>(clip)) {
            captured_.push_back(clip);
            const auto position = wave->getPosition();
            result.takes.push_back({ wave->getOriginalFile(), target_, position.getStart().inSeconds(), position.getOffset().inSeconds(), position.getLength().inSeconds() });
        }
    finished_ = true;
    pending_ = std::move(result);
}

void AudioRecording::timerCallback()
{
    if (!edit_) return;
    if (latencyGuard_.poll(*edit_) && !stopRequested_) stop();
    if (recording_) {
        auto* device = engine_.getDeviceManager().deviceManager.getCurrentAudioDevice();
        if (!device || device->getActiveInputChannels().isZero() || device->getName() != audioDeviceName_
            || std::abs(device->getCurrentSampleRate() - sampleRate_) > 0.01) diagnostics_.report(RecordingFault::deviceLost);
        // The manager also counts callback-load estimates. Only a driver's
        // supported discontinuity counter is evidence of lost input here.
        if (device && initialXruns_ >= 0 && device->getXRunCount() > initialXruns_) diagnostics_.report(RecordingFault::inputOverrun);
    }
    if (pending_) {
        // Deliver outside the engine's recordingFinished stack. Callers may then
        // detach and replace the runtime after importing the completed files.
        auto result = std::move(*pending_); pending_.reset(); stopTimer();
        if (diagnostics_.fault() != RecordingFault::none) result.fault = diagnostics_.fault();
        if (latencyGuard_.changed()) result.fault = RecordingFault::pluginLatencyChanged;
        if (result.fault == RecordingFault::pluginLatencyChanged) result.warning = recording_
            ? juce::String::fromUTF8("플러그인 지연 보고가 바뀌어 녹음을 중단했습니다. 원본은 보존하며 녹음 위치를 자동 등록하지 않습니다.")
            : juce::String::fromUTF8("플러그인 지연 보고가 바뀌어 입력 모니터링을 중단했습니다.");
        if (result.fault != RecordingFault::none && result.warning.isEmpty()) result.warning = juce::String::fromUTF8("입력·버퍼·디스크 오류로 중단된 부분 녹음입니다. 원본 파일을 보존했습니다.");
        if (onFinished) onFinished(std::move(result));
        return;
    }
    if (!recording_) return;
    if (juce::Time::getMillisecondCounterHiRes() - startedMs_ > 3600000) diagnostics_.report(RecordingFault::deadline);
    const auto& transport = edit_->getTransport();
    if (diagnostics_.fault() != RecordingFault::none) stop();
    else if (!stopRequested_ && stopAtSeconds_ && transport.isRecording() && transport.getPosition().inSeconds() >= *stopAtSeconds_) stop();
    else if (!transport.isRecording() && !transport.isRecordingStopping()) {
        pending_ = AudioRecordingResult { {}, RecordingFault::engineWarning, juce::String::fromUTF8("녹음이 시작되지 않았거나 유효한 클립을 만들지 못했습니다. 원본 녹음 폴더를 확인하세요.") };
    }
}

}
