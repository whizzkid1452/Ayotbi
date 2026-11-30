#include "MidiRecording.h"
#include "AudioRecording.h"
#include "DeviceUpdates.h"
#include "MidiRecoveryCapture.h"

#include <algorithm>
#include <cmath>

namespace ayotbi::engine {
namespace te = tracktion::engine;
namespace {
std::string newId() { return juce::Uuid().toString().toStdString(); }

MidiBackup backup(te::MidiClip& clip, const project::Project& project)
{
    auto sequence = clip.getSequence().exportToPlaybackMidiSequence(clip, te::MidiList::TimeBase::beatsRaw, false);
    const auto& tempo = clip.edit.tempoSequence;
    const auto start = project::ticksAtSeconds(project, clip.getPosition().getStart().inSeconds());
    if (!start) throw std::runtime_error("Cannot resolve the MIDI backup start");

    const auto contentStart = clip.getContentStartBeat();
    for (int index = 0; index < sequence.getNumEvents(); ++index) {
        auto& message = sequence.getEventPointer(index)->message;
        const auto beat = contentStart + tracktion::BeatDuration::fromBeats(message.getTimeStamp());
        const auto seconds = std::max(0.0, tempo.toTime(beat).inSeconds());
        const auto tick = project::ticksAtSeconds(project, seconds);
        if (!tick) throw std::runtime_error("Cannot resolve a MIDI backup event");

        const auto relative = std::max<std::int64_t>(0, tick->value - start->value);
        message.setTimeStamp(static_cast<double>(relative) * 960.0 / project.ticksPerQuarter);
    }

    juce::MidiFile file; file.setTicksPerQuarterNote(960); file.addTrack(sequence);
    juce::MemoryOutputStream output;
    if (!file.writeTo(output, 0)) throw std::runtime_error("Cannot encode the MIDI recording backup");
    const auto* bytes = static_cast<const char*>(output.getData());
    return { newId(), { bytes, bytes + output.getDataSize() } };
}

void appendTake(MidiRecordingResult& result, te::MidiClip& clip, const project::Project& project, const project::Id& trackId)
{
    result.backups.push_back(backup(clip, project));
    const auto& sequence = clip.getSequence();
    if (sequence.getNumSysExEvents() != 0) {
        result.error = storage::StoreError { "midi_events_unsupported", "SysEx가 포함된 녹음은 원본 MIDI 백업에서 확인해주세요.", {} };
        return;
    }
    if (static_cast<std::int64_t>(sequence.getNumNotes()) + sequence.getNumControllerEvents() > 100000) {
        result.error = storage::StoreError { "midi_take_too_large", "한 테이크의 MIDI 이벤트 100,000개 제한을 넘었습니다. MIDI 백업을 확인하세요.", {} };
        return;
    }
    const auto position = project::ticksAtSeconds(project, clip.getPosition().getStart().inSeconds());
    const auto end = project::ticksAtSeconds(project, clip.getPosition().getEnd().inSeconds());
    if (!position || !end || end->value <= position->value) {
        result.error = storage::StoreError { "midi_range", "MIDI 녹음 위치가 유효하지 않습니다.", {} }; return;
    }
    project::Pattern pattern; pattern.length.value = end->value - position->value;
    for (const auto* note : sequence.getNotes()) {
        const auto begin = project::ticksAtSeconds(project, note->getEditStartTime(clip).inSeconds());
        const auto finish = project::ticksAtSeconds(project, note->getEditEndTime(clip).inSeconds());
        if (!begin || !finish || note->getVelocity() < 1 || note->getVelocity() > 127) {
            result.error = storage::StoreError { "midi_note", "녹음된 노트 정보가 유효하지 않습니다.", {} }; return;
        }
        const auto left = std::max(position->value, begin->value);
        const auto right = std::min(end->value, finish->value);
        if (left >= right) continue;
        pattern.notes.emplace(newId(), project::Note { { left - position->value }, { right - left }, note->getNoteNumber(), note->getVelocity() });
    }
    int order = 0;
    for (const auto* event : sequence.getControllerEvents()) {
        const auto type = event->getType();
        const bool bend = type == te::MidiControllerEvent::pitchWheelType;
        if (!bend && (type < 0 || type > 127)) {
            result.error = storage::StoreError { "midi_events_unsupported", "프로그램 변경이나 압력 이벤트가 포함된 녹음은 원본 MIDI 백업에서 확인해주세요.", {} };
            return;
        }
        const auto tick = project::ticksAtSeconds(project, event->getEditTime(clip).inSeconds());
        if (!tick || *tick < *position || *tick >= *end) continue;

        pattern.controls.emplace(newId(), project::MidiControl { { tick->value - position->value }, bend ? -1 : type,
            bend ? event->getControllerValue() : event->getControllerValue() >> 7, order++ });
    }

    if (pattern.notes.empty() && pattern.controls.empty()) return;
    const auto patternId = newId();
    result.commands.commands.push_back(project::Put<project::Pattern> { patternId, pattern });
    result.commands.commands.push_back(project::Put<project::MidiClip> { newId(), { trackId, patternId, *position, {}, pattern.length } });
}

void appendCyclePasses(MidiRecordingResult& result, MidiRecoveryCapture& capture, const project::Project& project,
    const project::Id& track, tracktion::TimeRange cycle, double stoppedAt)
{
    using project::Ticks;
    const auto begin = capture.origin();
    const auto end = project::ticksAtSeconds(project, cycle.getEnd().inSeconds());
    const auto stopped = capture.recordingTick(stoppedAt);
    if (!end || !stopped || *end <= begin || *stopped <= begin) return;

    const auto span = end->value - begin.value;
    const auto total = stopped->value - begin.value;
    auto sequence = capture.messages();
    sequence.updateMatchedPairs();
    std::map<std::int64_t, project::Pattern> passes;
    constexpr std::size_t eventLimit = 100000;
    std::size_t events = 0;
    int order = 0;
    const auto ticks = [&](double midiTick) {
        return std::clamp<std::int64_t>(std::llround(midiTick * project.ticksPerQuarter / 960.0), 0, total);
    };
    for (int index = 0; index < sequence.getNumEvents(); ++index) {
        const auto* event = sequence.getEventPointer(index);
        const auto& message = event->message;
        const auto start = ticks(message.getTimeStamp());
        if (start >= total || message.isNoteOff()) continue;
        if (message.isNoteOn()) {
            const auto finish = event->noteOffObject ? ticks(event->noteOffObject->message.getTimeStamp()) : total;
            for (auto from = start; from < finish;) {
                if (++events > eventLimit) throw std::runtime_error("MIDI 루프의 노트와 표현 이벤트가 100,000개를 넘었습니다.");
                const auto pass = from / span;
                const auto local = from % span;
                const auto length = std::min(finish - from, span - local);
                passes[pass].notes.emplace(newId(), project::Note { { local }, { length }, message.getNoteNumber(), message.getVelocity() });
                from += length;
            }
        } else if (message.isController() || message.isPitchWheel()) {
            if (++events > eventLimit) throw std::runtime_error("MIDI 루프의 노트와 표현 이벤트가 100,000개를 넘었습니다.");
            const auto controller = message.isPitchWheel() ? -1 : message.getControllerNumber();
            const auto value = message.isPitchWheel() ? message.getPitchWheelValue() : message.getControllerValue();
            passes[start / span].controls.emplace(newId(), project::MidiControl { { start % span }, controller, value, order++ });
        } else if (message.isSysEx() || message.isProgramChange() || message.isAftertouch() || message.isChannelPressure()) {
            throw std::runtime_error("프로그램 변경·압력·SysEx가 포함된 연주는 MIDI 원본 백업에서 확인해주세요.");
        }
    }

    for (auto& [pass, pattern] : passes) {
        pattern.length = Ticks { std::min(span, total - pass * span) };
        const auto id = newId();
        const auto length = pattern.length;
        result.commands.commands.emplace_back(project::Put<project::Pattern> { id, std::move(pattern) });
        result.commands.commands.emplace_back(project::Put<project::MidiClip> { newId(), { track, id, begin, {}, length } });
    }
}
}

MidiRecording::MidiRecording(te::Engine& engine) : engine_(engine) {}
MidiRecording::~MidiRecording() { onFinished = {}; detach(); }

juce::Result MidiRecording::start(te::Edit& edit, const project::ProjectSnapshot& source,
    const juce::String& inputId, const project::Id& trackId, bool record, RecordingCountIn countIn,
    std::optional<double> stopAtSeconds, std::optional<tracktion::TimeRange> cycle)
{
    return begin(edit, source, inputId, trackId, record, countIn, stopAtSeconds, cycle, {});
}

juce::Result MidiRecording::attachToRecording(te::Edit& edit, const project::ProjectSnapshot& source,
    const juce::String& inputId, const project::Id& trackId, std::optional<tracktion::TimeRange> cycle,
    std::function<void()> stopTransport)
{
    if (!stopTransport) return juce::Result::fail(juce::String::fromUTF8("공유 녹음의 정지 경로가 연결되지 않았습니다."));

    return begin(edit, source, inputId, trackId, true, RecordingCountIn::off, {}, cycle, std::move(stopTransport));
}

juce::Result MidiRecording::begin(te::Edit& edit, const project::ProjectSnapshot& source,
    const juce::String& inputId, const project::Id& trackId, bool record, RecordingCountIn countIn,
    std::optional<double> stopAtSeconds, std::optional<tracktion::TimeRange> cycle, std::function<void()> stopTransport)
{
    if (active()) return juce::Result::fail(juce::String::fromUTF8("이미 MIDI 입력 중입니다."));
    const auto track = source.project->tracks.find(trackId);
    if (track == source.project->tracks.end() || track->second.kind != project::TrackKind::midi)
        return juce::Result::fail(juce::String::fromUTF8("MIDI 트랙을 선택해주세요."));
    if (stopAtSeconds && (!record || !std::isfinite(*stopAtSeconds) || *stopAtSeconds > 86400
        || *stopAtSeconds <= edit.getTransport().getPosition().inSeconds()))
        return juce::Result::fail(juce::String::fromUTF8("펀치 종료 위치가 유효하지 않습니다."));
    if (cycle && (!record || stopAtSeconds || cycle->getStart().inSeconds() < 0 || cycle->getEnd().inSeconds() > 86400
        || cycle->getLength().inSeconds() < minCycleRecordingSeconds))
        return juce::Result::fail(juce::String::fromUTF8("MIDI 루프 녹음 구간은 2초 이상이어야 합니다."));

    auto& devices = engine_.getDeviceManager(); flushDeviceUpdates(engine_);
    auto input = devices.findMidiInputDeviceForID(inputId);
    if (!input) return juce::Result::fail(juce::String::fromUTF8("MIDI 입력 장치를 찾지 못했습니다."));
    te::AudioTrack* target = nullptr;
    for (auto* candidate : te::getAudioTracks(edit))
        if (candidate->state.getProperty("ayotbiId").toString().toStdString() == trackId) target = candidate;
    if (!target) return juce::Result::fail(juce::String::fromUTF8("MIDI 실행 트랙을 찾지 못했습니다."));
    latencyGuard_.reset(); edit_ = &edit; source_ = source; target_ = trackId; targetItem_ = target->itemID;
    input_ = input; record_ = record; captureStarted_ = false; stopRequested_ = false; pending_.reset();
    for (auto& device : devices.getMidiInDevices()) device->setMonitorMode(te::InputDevice::MonitorMode::off);
    input_->setEnabled(true); input_->setMonitorMode(te::InputDevice::MonitorMode::on);
    input_->setChannelToUse(1); input_->setOverridingNoteVelocities(false); input_->setMinimumLengthMs(0);
    input_->setManualAdjustmentMs(0); input_->quantisation.setProportion(0);
    input_->mergeRecordings = false; input_->replaceExistingClips = false; input_->recordToNoteAutomation = false;
    flushDeviceUpdates(engine_);
    auto& transport = edit.getTransport();
    cycle_ = cycle;
    stopTransport_ = std::move(stopTransport);
    if (!stopTransport_) {
        transport.looping = cycle.has_value();
        if (cycle) {
            transport.setLoopRange(*cycle);
            transport.setPosition(cycle->getStart());
        }
        edit.setCountInMode(countInMode(countIn, record));
    } else if (transport.isPlayContextActive()) {
        // This stopped context may have been created while the MIDI endpoint was disabled.
        // Rebuild the device instances before the audio owner binds its input channels.
        transport.freePlaybackContext();
    }
    transport.ensureContextAllocated();
    bool assigned = false;
    for (auto* instance : edit.getAllInputDevices()) {
        if (!instance->getInputDevice().isMidi()) continue;
        for (auto* other : te::getAudioTracks(edit)) instance->setRecordingEnabled(other->itemID, false);
        if (instance->getInputDevice().getDeviceID() != inputId) continue;
        const auto route = instance->setTarget(targetItem_, true, &edit.getUndoManager(), 0);
        if (!route.has_value()) { const auto message = route.error(); detach(); return juce::Result::fail(message); }
        instance->setRecordingEnabled(targetItem_, record);
        if (!record) {
            try {
                monitored_ = std::make_unique<MidiRecoveryCapture>(*instance, source);
            } catch (const std::exception& failure) {
                detach();
                return juce::Result::fail(juce::String::fromUTF8(failure.what()));
            }
        }
        assigned = true;
    }
    if (!assigned) { detach(); return juce::Result::fail(juce::String::fromUTF8("MIDI 입력을 트랙에 연결하지 못했습니다.")); }
    stopAtSeconds_ = stopAtSeconds;
    startedMs_ = juce::Time::getMillisecondCounterHiRes();
    // An attached input must listen before the audio owner starts the shared transport.
    if (stopTransport_) transport.addListener(this);

    start_ = std::make_shared<PendingStart>();
    juce::MessageManager::callAsync([weak = juce::WeakReference(this), request = start_] {
        if (!weak || !weak->edit_ || weak->start_ != request) return;
        weak->start_.reset(); weak->edit_->dispatchPendingUpdatesSynchronously();
        if (!weak->stopTransport_) {
            auto& ready = weak->edit_->getTransport();
            ready.addListener(weak.get());
            if (weak->record_) ready.record(false); else ready.play(false);
        }
        try { weak->latencyGuard_.arm(*weak->edit_); }
        catch (const std::exception&) {
            weak->latencyGuard_.invalidate();
            weak->stop();
        }
        weak->startTimerHz(10);
    });
    return juce::Result::ok();
}

void MidiRecording::panic()
{
    if (!edit_) return;
    for (auto* track : te::getAudioTracks(*edit_))
        for (auto* plugin : track->pluginList.getPlugins()) { plugin->midiPanic(); plugin->reset(); }
}

bool MidiRecording::canRecoverPerformance() const
{
    return monitored_ && !start_ && !stopRequested_ && !pending_
        && edit_ && edit_->getTransport().isPlaying();
}

juce::Result MidiRecording::recoverPerformance(const project::ProjectSnapshot& current)
{
    if (!canRecoverPerformance() || current.generation != source_.generation || current.revision != source_.revision)
        return juce::Result::fail(juce::String::fromUTF8("현재 곡의 MIDI 입력 듣기 중에 복원할 수 있습니다."));

    const double position = edit_->getTransport().getPosition().inSeconds();
    auto events = monitored_->recentPerformance(position);
    if (monitored_->failed())
        return juce::Result::fail(juce::String::fromUTF8("MIDI 입력이 버퍼 한도를 넘었거나 입력 시각이 잘못되어 연주를 복원할 수 없습니다."));
    if (events.getNumEvents() == 0)
        return juce::Result::fail(juce::String::fromUTF8("최근 30초 동안 복원할 MIDI 연주가 없습니다."));

    const auto begin = tracktion::TimePosition::fromSeconds(events.getStartTime());
    const auto last = edit_->tempoSequence.toBeats(tracktion::TimePosition::fromSeconds(events.getEndTime()));
    const auto end = edit_->tempoSequence.toTime(last + tracktion::BeatDuration::fromBeats(1.0 / source_.project->ticksPerQuarter));
    auto* track = te::findAudioTrackForID(*edit_, targetItem_);
    if (!track) return juce::Result::fail(juce::String::fromUTF8("입력을 듣던 MIDI 트랙을 찾지 못했습니다."));

    auto clip = track->insertMIDIClip("MIDI", { begin, end }, nullptr);
    if (!clip) return juce::Result::fail(juce::String::fromUTF8("직전 연주를 MIDI 클립으로 변환하지 못했습니다."));
    const juce::ScopeGuard removeRuntimeClip { [&] { clip->removeFromParent(); } };
    MidiRecordingResult result;
    try {
        clip->getSequence().importMidiSequence(events, edit_, begin, nullptr);
        appendTake(result, *clip, *source_.project, target_);
    } catch (const std::exception& failure) {
        return juce::Result::fail(juce::String::fromUTF8(failure.what()));
    }
    if (result.error) result.commands.commands.clear();
    if (!result.error && result.commands.commands.empty())
        return juce::Result::fail(juce::String::fromUTF8("복원할 노트나 MIDI 표현 이벤트가 없습니다."));

    stop();
    pending_ = std::move(result);
    return juce::Result::ok();
}

void MidiRecording::stop()
{
    if (!edit_ || stopRequested_) return;
    if (stopTransport_) {
        stopTransport_();
        return;
    }

    transportStopping();
    edit_->getTransport().stop(false, false);
    panic();
    if (!record_) pending_ = MidiRecordingResult {};
}

void MidiRecording::transportStopping()
{
    if (!edit_ || stopRequested_) return;
    stopRequested_ = true;
    if (cycle_) {
        if (const auto* context = edit_->getTransport().getCurrentPlaybackContext())
            cycleStop_ = context->getUnloopedPosition().inSeconds();
    }
    if (start_) { start_.reset(); pending_ = MidiRecordingResult {}; startTimerHz(10); }
}

void MidiRecording::detach()
{
    monitored_.reset();
    stopAtSeconds_.reset();
    stopTransport_ = {};
    cycle_.reset();
    cycleStop_.reset();
    stopTimer(); start_.reset(); latencyGuard_.reset(); recovery_.reset(); recoveryError_.reset();
    if (edit_) {
        edit_->getTransport().stop(false, false); edit_->getTransport().removeListener(this); panic();
        for (auto& clip : captured_) clip->removeFromParent();
    }
    captured_.clear(); pending_.reset(); edit_ = nullptr; record_ = false;
    if (input_) { input_->setMonitorMode(te::InputDevice::MonitorMode::off); input_->setEnabled(false); input_.reset(); }
}

void MidiRecording::recordingAboutToStart(te::InputDeviceInstance& input, te::EditItemID target)
{
    if (input_ && target == targetItem_ && input.getInputDevice().getDeviceID() == input_->getDeviceID()) {
        captureStarted_ = true;
        if (record_) {
            try {
                recovery_ = std::make_unique<MidiRecoveryCapture>(input, source_, cycle_);
            } catch (const std::exception& error) { recoveryError_ = storage::StoreError { "midi_recovery_capture", error.what(), {} }; }
        }
    }
}

void MidiRecording::recordingStarted(te::SyncPoint start, std::optional<tracktion::TimeRange>)
{
    if (!recovery_) return;

    const auto origin = project::ticksAtSeconds(*source_.project, cycle_ ? cycle_->getStart().inSeconds() : start.time.inSeconds());
    if (origin) recovery_->setOrigin(*origin);
    else recoveryError_ = storage::StoreError { "midi_recovery_capture", "MIDI 복구 시작 위치가 유효하지 않습니다.", {} };
}

void MidiRecording::recordingFinished(te::InputDeviceInstance& input, te::EditItemID target, const juce::ReferenceCountedArray<te::Clip>& clips)
{
    if (!edit_ || !input_ || !captureStarted_ || target != targetItem_ || input.getInputDevice().getDeviceID() != input_->getDeviceID()) return;
    if (clips.isEmpty() && edit_->getTransport().isRecording() && !(cycle_ && stopRequested_)) {
        captureStarted_ = false;
        return;
    }
    MidiRecordingResult result; result.interrupted = !stopRequested_;
    try {
        for (auto* clip : clips) if (auto* midi = dynamic_cast<te::MidiClip*>(clip)) {
            captured_.push_back(clip);
            if (!cycle_) appendTake(result, *midi, *source_.project, target_);
        }
        if (cycle_ && recovery_) {
            auto backup = recovery_->snapshot();
            if (const auto* error = std::get_if<storage::StoreError>(&backup)) result.error = *error;
            else if (auto& raw = std::get<std::optional<MidiBackup>>(backup); raw) result.backups.push_back(std::move(*raw));

            if (cycleStop_ && !result.interrupted && !result.error && !recovery_->failed())
                appendCyclePasses(result, *recovery_, *source_.project, target_, *cycle_, *cycleStop_);
        }
    } catch (const std::exception& failure) { result.error = storage::StoreError { "midi_capture", failure.what(), {} }; }
    if (result.error) result.commands.commands.clear();
    pending_ = std::move(result);
}

void MidiRecording::timerCallback()
{
    if (!edit_) return;
    if (monitored_) monitored_->drainRecent(edit_->getTransport().getPosition().inSeconds());
    if (recovery_) {
        try { recovery_->drain(); }
        catch (const std::exception& error) { recoveryError_ = storage::StoreError { "midi_recovery_capture", error.what(), {} }; }
        if (recovery_->failed()) {
            recoveryError_ = storage::StoreError { "midi_recovery_overflow", "MIDI 복구 버퍼의 크기·이벤트·시간 조건을 벗어나 녹음을 중단했습니다. 완료된 원본 MIDI 백업을 확인하세요.", {} };
        }
    }
    if (recoveryError_) {
        if (!stopRequested_) stop();
        if (pending_) { pending_->commands.commands.clear(); pending_->interrupted = true; pending_->error = recoveryError_; }
    }
    if (latencyGuard_.poll(*edit_)) {
        if (!stopRequested_) stop();
        if (!pending_ && (!record_ || !captureStarted_)) pending_ = MidiRecordingResult {};
        if (!pending_) return;
        pending_->commands.commands.clear(); pending_->interrupted = true;
        pending_->error = storage::StoreError { "midi_latency_changed", record_
            ? "플러그인 지연 보고가 바뀌어 녹음을 중단했습니다. MIDI 원본을 보존하며 노트를 자동 등록하지 않습니다."
            : "플러그인 지연 보고가 바뀌어 MIDI 모니터링을 중단했습니다.", {} };
    }
    if (pending_) {
        auto result = std::move(*pending_); pending_.reset(); stopTimer();
        if (onFinished) onFinished(std::move(result));
        return;
    }
    if (!input_ || !input_->isEnabled() || !engine_.getDeviceManager().findMidiInputDeviceForID(input_->getDeviceID())
        || juce::Time::getMillisecondCounterHiRes() - startedMs_ > 3600000) {
        stop();
        if (!pending_) pending_ = MidiRecordingResult { {}, {}, storage::StoreError { "midi_disconnected", "MIDI 입력이 해제되었거나 녹음 시간 제한에 도달했습니다.", {} }, true };
        else pending_->interrupted = true;
    } else if (!stopRequested_ && stopAtSeconds_ && edit_->getTransport().isRecording()
        && edit_->getTransport().getPosition().inSeconds() >= *stopAtSeconds_) {
        stop();
    } else if (record_ && !edit_->getTransport().isRecording() && !edit_->getTransport().isRecordingStopping()) {
        if (stopRequested_) {
            pending_ = MidiRecordingResult {};
            return;
        }

        pending_ = MidiRecordingResult { {}, {}, storage::StoreError { "midi_not_recording", "MIDI 녹음을 시작하지 못했습니다.", {} }, false };
    }
}

storage::StoreResult<std::optional<MidiBackup>> MidiRecording::recoveryBackup()
{ return recovery_ ? recovery_->snapshot() : storage::StoreResult<std::optional<MidiBackup>> { std::optional<MidiBackup> {} }; }
project::Ticks MidiRecording::recoveryPosition() const { return recovery_ ? recovery_->origin() : project::Ticks {}; }

}
