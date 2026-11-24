#include "AudioRecording.h"
#include "DeviceUpdates.h"

#include <algorithm>
#include <cmath>
#include <set>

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
        || (configuration.channels < 1 || configuration.channels > maxRecordingInputChannels)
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
    const AudioDeviceConfiguration& configuration, bool record, bool monitor, RecordingCountIn countIn, std::optional<double> stopAtSeconds,
    std::optional<tracktion::TimeRange> cycle)
{
    return start(edit, std::vector<project::Id> { target }, destination, configuration, record, monitor, countIn, stopAtSeconds, cycle);
}

juce::Result AudioRecording::start(te::Edit& edit, const std::vector<project::Id>& targets, const juce::File& destination,
    const AudioDeviceConfiguration& configuration, bool record, bool monitor, RecordingCountIn countIn, std::optional<double> stopAtSeconds,
    std::optional<tracktion::TimeRange> cycle, std::function<juce::Result()> attachCompanion)
{
    if (active()) return juce::Result::fail(juce::String::fromUTF8("이미 입력 모니터링 또는 녹음 중입니다."));
    if (stopAtSeconds && (!record || !std::isfinite(*stopAtSeconds) || *stopAtSeconds > 86400
        || *stopAtSeconds <= edit.getTransport().getPosition().inSeconds()))
        return juce::Result::fail(juce::String::fromUTF8("펀치 종료 위치가 유효하지 않습니다."));
    if (cycle && (!record || stopAtSeconds || cycle->getStart().inSeconds() < 0.0
        || cycle->getEnd().inSeconds() > 86400.0 || cycle->getLength().inSeconds() < minCycleRecordingSeconds))
        return juce::Result::fail(juce::String::fromUTF8("루프 녹음 구간은 2초 이상이어야 합니다."));


    const bool multitrack = targets.size() > 1;
    const bool validChannels = multitrack
        ? record && targets.size() == static_cast<std::size_t>(configuration.channels)
        : configuration.channels == 1 || configuration.channels == 2;
    const std::set<project::Id> distinct(targets.begin(), targets.end());
    if (targets.empty() || !validChannels || distinct.size() != targets.size() || configuration.channels > maxRecordingInputChannels)
        return juce::Result::fail(juce::String::fromUTF8("각 입력 채널에 서로 다른 오디오 트랙을 지정해주세요."));

    const auto tracks = te::getAudioTracks(edit);
    std::vector<te::EditItemID> targetItems;
    for (const auto& target : targets) {
        const auto found = std::ranges::find_if(tracks, [&](const auto* track) {
            return track->state.getProperty("ayotbiId").toString().toStdString() == target;
        });
        if (found == tracks.end()) return juce::Result::fail(juce::String::fromUTF8("녹음할 오디오 트랙을 선택해주세요."));

        targetItems.push_back((*found)->itemID);
    }

    auto& devices = engine_.getDeviceManager();
    flushDeviceUpdates(engine_);
    auto* device = devices.deviceManager.getCurrentAudioDevice();
    if (!device || device->getActiveInputChannels().countNumberOfSetBits() < configuration.channels)
        return juce::Result::fail(juce::String::fromUTF8("선택한 입력에 녹음 트랙 수만큼 채널이 필요합니다."));
    if (record) {
        if (const auto result = destination.createDirectory(); result.failed()) return result;

        const auto freeBytes = destination.getBytesFreeOnVolume();
        if (freeBytes < 256 * 1024 * 1024) return juce::Result::fail(juce::String::fromUTF8("녹음에는 여유 공간 256MiB 이상이 필요합니다."));
    }

    // The waveform device list is rebuilt when stereo pairs change.
    for (int channel = 0; channel < configuration.channels; channel += 2)
        devices.setDeviceInChannelStereo(channel, !multitrack && configuration.channels == 2);
    devices.dispatchPendingUpdates();
    std::map<juce::String, Input> armed;
    const auto channelWidth = multitrack ? 1 : configuration.channels;
    for (auto* input : devices.getWaveInputDevices()) {
        input->setMonitorMode(te::InputDevice::MonitorMode::off);
        const auto channels = input->getChannels();
        if (!input->isEnabled() || channels.size() != static_cast<std::size_t>(channelWidth)) continue;

        const auto channel = channels.front().indexInDevice;
        if (channel < 0 || static_cast<std::size_t>(channel) >= targets.size()) continue;

        const auto index = static_cast<std::size_t>(channel);
        armed.emplace(input->getDeviceID(), Input { targets[index], targetItems[index] });
        input->setBitDepth(24);
        input->setOutputFormat("WAV");
        input->setInputGainDb(0);
        input->setRecordTriggerDb(-60);
        input->setMergeMode(te::WaveInputDevice::getMergeModes()[0]);
        input->setRecordAdjustmentMs(configuration.manualAdjustmentMs);
        if (record) {
            const auto mask = multitrack ? "input-" + juce::String(channel + 1) + "-take_%take%" : "take_%take%";
            input->setFilenameMask(destination.getChildFile(mask).getFullPathName());
        }
    }
    if (armed.size() != targets.size()) return juce::Result::fail(juce::String::fromUTF8("선택한 입력 채널을 엔진에 연결할 수 없습니다."));

    edit.setCountInMode(countInMode(countIn, record));
    auto& transport = edit.getTransport();
    transport.looping = cycle.has_value();
    if (cycle) {
        transport.setLoopRange(*cycle);
        transport.setPosition(cycle->getStart());
    }
    transport.ensureContextAllocated();
    std::size_t assigned = 0;
    for (auto* instance : edit.getAllInputDevices()) {
        auto& input = instance->getInputDevice();
        if (input.getDeviceType() != te::InputDevice::waveDevice) continue;

        for (const auto& target : instance->getTargets()) instance->setRecordingEnabled(target, false);
        const auto binding = armed.find(input.getDeviceID());
        if (binding == armed.end()) continue;

        const auto route = instance->setTarget(binding->second.item, true, &edit.getUndoManager(), 0);
        if (!route.has_value()) return juce::Result::fail(route.error());

        instance->setRecordingEnabled(binding->second.item, record);
        ++assigned;
    }
    if (assigned != targets.size()) return juce::Result::fail(juce::String::fromUTF8("일부 입력을 녹음 트랙으로 보낼 수 없습니다."));
    if (monitor)
        for (auto* input : devices.getWaveInputDevices())
            if (armed.contains(input->getDeviceID())) input->setMonitorMode(te::InputDevice::MonitorMode::on);

    diagnostics_.clear();
    latencyGuard_.reset();
    edit_ = &edit;
    inputs_ = std::move(armed);
    collected_ = {};
    recording_ = record;
    finished_ = false;
    stopRequested_ = false;
    pending_.reset();
    initialXruns_ = device->getXRunCount(); audioDeviceName_ = device->getName(); sampleRate_ = device->getCurrentSampleRate();
    stopAtSeconds_ = stopAtSeconds;
    startedMs_ = juce::Time::getMillisecondCounterHiRes();
    if (attachCompanion) {
        const auto attached = attachCompanion();
        if (attached.failed()) {
            detach();
            return attached;
        }
    }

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
    if (!edit_ || stopRequested_) return;
    stopRequested_ = true;
    if (onStopping) onStopping();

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
    inputs_.clear();
    collected_ = {};
    for (auto* input : engine_.getDeviceManager().getWaveInputDevices()) input->setMonitorMode(te::InputDevice::MonitorMode::off);
}

void AudioRecording::recordingAboutToStart(te::InputDeviceInstance& input, te::EditItemID target)
{
    const auto entry = inputs_.find(input.getInputDevice().getDeviceID());
    if (edit_ && entry != inputs_.end() && entry->second.item == target) entry->second.started = true;
}

void AudioRecording::recordingFinished(te::InputDeviceInstance& input, te::EditItemID target,
    const juce::ReferenceCountedArray<te::Clip>& clips)
{
    const auto entry = inputs_.find(input.getInputDevice().getDeviceID());
    if (!edit_ || finished_ || entry == inputs_.end()) return;

    auto& binding = entry->second;
    if (binding.finished || !binding.started || binding.item != target) return;
    if (clips.isEmpty() && edit_->getTransport().isRecording()) {
        binding.started = false;
        return;
    }

    const auto takeCount = collected_.takes.size();
    for (auto* clip : clips)
        if (const auto* wave = dynamic_cast<te::WaveAudioClip*>(clip)) {
            captured_.push_back(clip);
            const auto position = wave->getPosition();
            collected_.takes.push_back({ wave->getOriginalFile(), binding.track,
                position.getStart().inSeconds(), position.getOffset().inSeconds(), position.getLength().inSeconds() });
        }
    if (collected_.takes.size() == takeCount) collected_.fault = RecordingFault::engineWarning;
    binding.finished = true;

    if (std::ranges::all_of(inputs_, [](const auto& route) { return route.second.finished; })) {
        if (!stopRequested_ && !edit_->getTransport().isRecording() && collected_.fault == RecordingFault::none)
            collected_.fault = RecordingFault::engineWarning;

        finished_ = true;
        pending_ = std::move(collected_);
    }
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
    if (!transport.isRecording() && !transport.isRecordingStopping()) {
        collected_.fault = RecordingFault::engineWarning;
        collected_.warning = juce::String::fromUTF8("일부 입력에서 녹음 클립을 완료하지 못했습니다. 원본 녹음 폴더를 확인하세요.");
        finished_ = true;
        pending_ = std::move(collected_);
    } else if (!stopRequested_ && (diagnostics_.fault() != RecordingFault::none
        || (stopAtSeconds_ && transport.isRecording() && transport.getPosition().inSeconds() >= *stopAtSeconds_))) {
        stop();
    }
}

}
