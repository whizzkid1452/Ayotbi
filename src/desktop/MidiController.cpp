#include "DesktopController.h"
#include "MidiFileExchange.h"
#include <algorithm>
#include "storage/FileIO.h"
#include <cmath>
#include <limits>

namespace ayotbi::desktop {
namespace te = tracktion::engine;
namespace {
std::string newId() { return juce::Uuid().toString().toStdString(); }
constexpr auto keyboardName = "Ayotbi Keyboard";
}

void DesktopController::registerPlugins(const std::vector<juce::PluginDescription>& descriptions)
{
    for (const auto& description : descriptions) {
        plugins_.insert_or_assign(plugins::pluginIdentity(description), description);
        // Older probe projects used Tracktion's path-dependent identifier.
        plugins_.insert_or_assign(te::createIdentifierString(description).toStdString(), description);
        engine_->getPluginManager().knownPluginList.addType(description);
    }
}

const std::set<project::Id>& DesktopController::missingPluginInstances() const
{
    return runtime().missingInstances();
}

std::vector<juce::PluginDescription> DesktopController::instruments() const
{
    std::vector<juce::PluginDescription> result;
    for (const auto& description : engine_->getPluginManager().knownPluginList.getTypes())
        if (description.isInstrument) result.push_back(description);
    return result;
}

bool DesktopController::editMidi(const project::MidiEdit& edit, const project::ProjectSnapshot& expected)
{
    const auto current = snapshot();
    if (current.generation != expected.generation || current.revision != expected.revision) {
        changed(juce::String::fromUTF8("편집 중 프로젝트가 바뀌었습니다. 다시 시도해주세요.")); return false;
    }
    auto planned = project::planMidiEdit(*current.project, edit);
    if (const auto* errors = std::get_if<project::ValidationIssues>(&planned)) {
        changed(errors->empty() ? juce::String::fromUTF8("노트 편집 실패") : juce::String(errors->front().message)); return false;
    }
    return execute(std::get<project::Apply>(std::move(planned)));
}

void DesktopController::addMidiTrack()
{
    auto order = snapshot().project->trackOrder;
    const auto id = newId(); order.push_back(id);
    project::Track track; track.kind = project::TrackKind::midi; track.name = "MIDI " + std::to_string(order.size());
    project::Route route; route.sourceTrackId = id;
    execute(project::Apply { { project::Put<project::Track> { id, track }, project::Put<project::Route> { newId(), route }, project::SetTrackOrder { order } } });
}

void DesktopController::scanInstrument(const juce::File& file, const project::Id& autoConnect)
{
    scanPluginForRole(file, autoConnect, true);
}
void DesktopController::scanEffect(const juce::File& file, const project::Id& autoConnect)
{
    scanPluginForRole(file, autoConnect, false);
}
void DesktopController::scanPluginForRole(const juce::File& file, const project::Id& autoConnect, bool instrument)
{
    if (editingLocked() || busy() || inputActive()) return;
    if (!file.exists()) { changed(juce::String::fromUTF8("플러그인 파일을 찾지 못했습니다. 빌드 또는 설치 상태를 확인하세요.")); return; }
    busy_ = true; changed(juce::String::fromUTF8("별도 프로세스에서 플러그인을 검사하는 중…"));
    const auto generation = snapshot().generation;
    const auto catalogue = catalogueFile_;
    io_.addJob([owner = std::weak_ptr(completion_), generation, file, catalogue, autoConnect, instrument] {
        auto scanned = plugins::scanPlugin(file);
        if (const auto* descriptions = std::get_if<std::vector<juce::PluginDescription>>(&scanned)) {
            auto saved = plugins::saveCatalogue(catalogue, *descriptions);
            if (const auto* error = std::get_if<storage::StoreError>(&saved)) scanned = *error;
        }
        post(owner, [result = std::move(scanned), generation, autoConnect, instrument](DesktopController& self) {
            self.busy_ = false;
            if (const auto* error = std::get_if<storage::StoreError>(&result)) { self.changed(error->message); return; }
            const auto& descriptions = std::get<std::vector<juce::PluginDescription>>(result);
            self.registerPlugins(descriptions);
            if (std::none_of(descriptions.begin(), descriptions.end(), [instrument](const auto& description) { return description.isInstrument == instrument; })) {
                self.changed(instrument ? juce::String::fromUTF8("이 파일에는 연결할 악기가 없습니다. 악기 VST3를 선택해주세요.")
                    : juce::String::fromUTF8("이 파일에는 연결할 오디오 효과가 없습니다. 효과 VST3를 선택해주세요.")); return;
            }
            if (!autoConnect.empty() && self.snapshot().generation == generation
                && descriptions.size() == 1 && descriptions.front().isInstrument == instrument) {
                const auto identity = plugins::pluginIdentity(descriptions.front());
                if (instrument) self.connectInstrument(autoConnect, identity); else self.connectEffect(autoConnect, identity);
                return;
            }
            self.changed(juce::String::fromUTF8("검사 완료 · 목록에서 해당 종류의 플러그인을 선택해 연결하세요."));
        });
    });
}

void DesktopController::assignPadSample(const juce::File& file, const project::Id& trackId, int note, const project::ProjectSnapshot& source)
{
    const auto current = snapshot();
    if (current.generation != source.generation || current.revision != source.revision) {
        changed(juce::String::fromUTF8("곡이 변경됐습니다. 패드와 WAV를 다시 선택해주세요."));
        return;
    }
    const auto track = source.project->tracks.find(trackId);
    if (!file.hasFileExtension("wav") || note < project::firstDrumPadNote || note >= project::firstDrumPadNote + project::drumPadCount
        || track == source.project->tracks.end() || track->second.kind != project::TrackKind::midi || track->second.frozen) {
        changed(juce::String::fromUTF8("고정되지 않은 MIDI 트랙과 패드에 WAV 파일을 선택해주세요."));
        return;
    }
    if (track->second.drumPads.empty() && hasTrackInstrument(trackId, source)) {
        changed(juce::String::fromUTF8("드럼 키트를 쓰려면 기존 악기를 제거하거나 새 MIDI 트랙을 선택해주세요."));
        return;
    }

    startAudioImport(file, false, [source, trackId, note](DesktopController& self, const ImportedAudio& audio) {
        const auto now = self.snapshot();
        if (now.generation != source.generation || now.revision != source.revision) {
            self.changed(juce::String::fromUTF8("WAV를 읽는 동안 곡이 변경됐습니다. 패드 배정을 다시 실행해주세요."));
            return;
        }

        auto updated = now.project->tracks.at(trackId);
        updated.drumPads[note] = { audio.hash, audio.name };
        project::Apply edit;
        if (!now.project->assets.contains(audio.hash))
            edit.commands.emplace_back(project::Put<project::AudioAsset> { audio.hash, audio.asset });
        edit.commands.emplace_back(project::Put<project::Track> { trackId, std::move(updated), project::PutMode::replace });
        if (self.execute(std::move(edit))) self.changed(juce::String::fromUTF8("패드 WAV 배정 완료"));
    });
}

void DesktopController::clearPadSample(const project::Id& trackId, int note)
{
    if (editingLocked() || busy() || inputActive()) return;
    const auto source = snapshot();
    const auto target = source.project->tracks.find(trackId);
    if (target == source.project->tracks.end() || target->second.frozen) return;

    auto track = target->second;
    if (track.drumPads.erase(note) == 0) return;
    if (execute(project::Apply { { project::Put<project::Track> { trackId, std::move(track), project::PutMode::replace } } }))
        changed(juce::String::fromUTF8("패드 WAV 배정 해제"));
}

void DesktopController::connectInstrument(const project::Id& trackId, const std::string& identity)
{
    if (editingLocked() || busy() || inputActive()) return;
    const auto source = snapshot();
    const auto track = source.project->tracks.find(trackId);
    const auto description = plugins_.find(identity);
    if (track == source.project->tracks.end() || track->second.kind != project::TrackKind::midi
        || description == plugins_.end() || !description->second.isInstrument) {
        changed(juce::String::fromUTF8("MIDI 트랙과 검사된 악기를 선택해주세요.")); return;
    }
    if (hasTrackInstrument(trackId, source)) {
        changed(juce::String::fromUTF8("이미 악기가 연결되어 있습니다. 믹서의 플러그인 목록에서 교체할 수 있습니다."));
        return;
    }
    auto updated = track->second;
    const auto id = newId(); updated.pluginChain.insert(updated.pluginChain.begin(), id);
    project::Plugin plugin; plugin.identifier = identity;
    if (execute(project::Apply { { project::Put<project::Plugin> { id, plugin },
        project::Put<project::Track> { trackId, updated, project::PutMode::replace } } }))
        changed(juce::String::fromUTF8("악기 연결 완료 · 미디 입력 듣기 또는 녹음을 시작하세요."));
}

std::vector<MidiDeviceChoice> DesktopController::midiDeviceChoices() const
{
    std::vector<MidiDeviceChoice> result;
    for (const auto& device : engine_->getDeviceManager().getMidiInDevices())
        result.push_back({ device->getDeviceID(), device->getName() });
    return result;
}

void DesktopController::prepareKeyboard()
{
    if (editingLocked() || busy() || inputActive() || keyboardId_.isNotEmpty()) return;
    auto& devices = engine_->getDeviceManager();
    devices.dispatchPendingMidiUpdates();
    for (const auto& device : devices.getMidiInDevices())
        if (device->getName() == keyboardName) { keyboardId_ = device->getDeviceID(); return; }
    const auto created = devices.createVirtualMidiDevice(keyboardName);
    if (created.failed()) { changed(created.getErrorMessage()); return; }
    devices.dispatchPendingMidiUpdates();
    for (const auto& device : devices.getMidiInDevices())
        if (device->getName() == keyboardName) { keyboardId_ = device->getDeviceID(); return; }
    changed(juce::String::fromUTF8("화면 건반 장치를 만들지 못했습니다."));
}

bool DesktopController::performanceKeyboardAvailable() const
{
    return !editingLocked() && keyboardId_.isNotEmpty() && midiRecorder_->usesInput(keyboardId_);
}

void DesktopController::sendKeyboardNote(int pitch, float velocity, bool on, KeyboardSource source)
{
    if (!performanceKeyboardAvailable() || pitch < 0 || pitch > 127 || !std::isfinite(velocity) || (on && velocity <= 0.0f))
        return;

    const auto origin = static_cast<unsigned>(source);
    auto& held = keyboardNotes_[static_cast<std::size_t>(pitch)];
    const auto next = on ? held | origin : held & ~origin;
    const bool send = (held == 0) != (next == 0);
    held = next;
    if (!send) return;

    const auto input = engine_->getDeviceManager().findMidiInputDeviceForID(keyboardId_);
    if (!input || !input->isEnabled()) return;

    auto message = on ? juce::MidiMessage::noteOn(1, pitch, juce::jlimit(0.0f, 1.0f, velocity)) : juce::MidiMessage::noteOff(1, pitch);
    message.setTimeStamp(juce::Time::getMillisecondCounterHiRes() * 0.001);
    input->handleIncomingMidiMessage(nullptr, message);
}

void DesktopController::releaseKeyboardNotes(KeyboardSource source)
{
    const auto origin = static_cast<unsigned>(source);
    for (std::size_t pitch = 0; pitch < keyboardNotes_.size(); ++pitch)
        if ((keyboardNotes_[pitch] & origin) != 0)
            sendKeyboardNote(static_cast<int>(pitch), 0.0f, false, source);
}

void DesktopController::startMidiInput(const juce::String& input, const project::Id& target, bool record,
    project::MidiCaptureOptions capture)
{
    if (editingLocked() || busy() || inputActive() || !applyPluginParameterEdits()) return;

    const auto source = snapshot();
    const auto track = source.project->tracks.find(target);
    if (track == source.project->tracks.end() || track->second.kind != project::TrackKind::midi
        || !track->second.enabled || !hasTrackInstrument(target, source)) {
        changed(juce::String::fromUTF8("MIDI 트랙에 악기를 먼저 연결해주세요.")); return;
    }
    if (track->second.frozen) {
        changed(juce::String::fromUTF8("MIDI 입력을 사용하려면 트랙 고정을 해제해주세요."));
        return;
    }
    if (hasPendingMidiBackup()) { changed(juce::String::fromUTF8("보존 중인 MIDI 원본을 먼저 내보내주세요.")); return; }
    if (!record) capture = {};
    const auto punch = record ? punchRange() : std::nullopt;
    const auto loop = record ? playbackLoop() : std::nullopt;
    std::optional<tracktion::TimeRange> cycle;
    if (loop && loop->enabled) {
        if (punch || capture.overdubClip) {
            changed(juce::String::fromUTF8("MIDI 루프 녹음 전에 펀치와 덧녹음을 끄세요."));
            return;
        }
        cycle = tracktion::TimeRange {
            tracktion::TimePosition::fromSeconds(project::secondsAtTicks(*source.project, loop->begin)),
            tracktion::TimePosition::fromSeconds(project::secondsAtTicks(*source.project, loop->end))
        };
    }
    const auto playhead = project::ticksAtSeconds(*source.project, positionSeconds());
    auto stopAt = punch ? std::optional(project::secondsAtTicks(*source.project, punch->end)) : std::nullopt;
    if (capture.overdubClip) {
        const auto clip = source.project->midiClips.find(*capture.overdubClip);
        if (punch || clip == source.project->midiClips.end() || clip->second.trackId != target) {
            changed(juce::String::fromUTF8("펀치를 끄고 녹음 트랙의 덧녹음 클립을 선택해주세요."));
            return;
        }

        const auto begin = clip->second.position.value;
        const auto& targetClip = clip->second;
        const auto phase = targetClip.loop ? targetClip.loop->phase.value : 0;
        const auto length = std::min(targetClip.length.value - phase, targetClip.playbackLength().value);
        if (!playhead || playhead->value < begin || playhead->value - begin >= length
            || length > std::numeric_limits<std::int64_t>::max() - begin) {
            changed(juce::String::fromUTF8("덧녹음할 클립 안에 재생 위치를 놓아주세요."));
            return;
        }
        stopAt = project::secondsAtTicks(*source.project, { begin + length });
    }
    stopPreview();
    if (!ensureAudioOutput()) return;

    runtime().stop();
    if (punch) {
        const auto start = playhead ? std::min(*playhead, punch->begin) : punch->begin;
        seek(project::secondsAtTicks(*source.project, start));
    }
    applyMetronome();
    const auto started = midiRecorder_->start(runtime().edit(), source, input, target, record, countIn_, stopAt, cycle);
    if (started.failed()) { changed(started.getErrorMessage()); return; }
    monitoringTracks_ = { target };
    if (record) recordingSource_ = source;
    recordingPunch_ = punch;
    midiCycle_ = cycle ? std::optional(project::TakeRange { loop->begin, loop->end }) : std::nullopt;
    midiCaptureOptions_ = std::move(capture);
    changed(midiCaptureOptions_.overdubClip ? juce::String::fromUTF8("MIDI 덧녹음 · 클립 끝에서 자동 정지합니다.")
        : punch ? juce::String::fromUTF8("MIDI 펀치 녹음 · 구간 끝에서 자동 정지합니다.")
        : cycle ? juce::String::fromUTF8("MIDI 루프 녹음 · 정지하면 패스별 테이크를 등록합니다.")
        : record ? juce::String::fromUTF8("MIDI 녹음 중 · 정지하면 노트와 원본을 보존합니다.") : juce::String::fromUTF8("MIDI 입력 듣기 · 화면 건반 또는 선택한 장치를 연주하세요."));
}

bool DesktopController::canRecoverMidiPerformance() const
{
    return midiRecorder_->canRecoverPerformance() && !editingLocked() && !busy();
}

void DesktopController::recoverMidiPerformance()
{
    if (!canRecoverMidiPerformance()) return;

    const auto source = snapshot();
    const auto result = midiRecorder_->recoverPerformance(source);
    if (result.failed()) {
        changed(result.getErrorMessage());
        return;
    }

    recordingSource_ = source;
    changed(juce::String::fromUTF8("직전 MIDI 연주를 새 클립에 등록하는 중…"));
}

storage::StoreResult<ImportedRecording> DesktopController::planRecordedMidi(const project::ProjectSnapshot& source,
    project::Apply commands, const project::MidiCaptureOptions& capture, std::optional<project::PunchRange> punch,
    std::optional<project::TakeRange> cycle)
{
    if (commands.commands.empty()) return ImportedRecording {};

    auto planned = project::planMidiCapture(*source.project, std::move(commands), capture);
    if (const auto* issues = std::get_if<project::ValidationIssues>(&planned))
        return storage::StoreError { issues->front().code, issues->front().message, {} };

    auto edit = std::get<project::Apply>(std::move(planned));
    if (punch && !edit.commands.empty()) {
        project::Id target;
        for (const auto& command : edit.commands)
            if (const auto* clip = std::get_if<project::Put<project::MidiClip>>(&command)) target = clip->value.trackId;

        auto punched = project::planPunchRecording(*source.project, target, *punch, std::move(edit), newId);
        if (const auto* issues = std::get_if<project::ValidationIssues>(&punched))
            return storage::StoreError { issues->front().code, issues->front().message, {} };

        edit = std::get<project::Apply>(std::move(punched));
    }
    std::vector<RecordedTakeSelection> selections;
    if (cycle)
        if (auto take = project::groupMidiCycle(edit, *cycle, newId()); take && take->group)
            selections.push_back(std::move(*take));

    return ImportedRecording { std::move(edit), std::move(selections) };
}

void DesktopController::finishMidiInput(engine::MidiRecordingResult result)
{
    if (mixedInput_) {
        if (result.backups.empty()) {
            auto raw = midiRecorder_->recoveryBackup();
            if (const auto* error = std::get_if<storage::StoreError>(&raw); error && !result.error) result.error = *error;
            if (auto* backup = std::get_if<std::optional<engine::MidiBackup>>(&raw); backup && *backup)
                result.backups.push_back(std::move(**backup));
        }
        mixedInput_->midi = std::move(result);
        finishMixedInput();
        return;
    }

    monitoringTracks_.clear();
    midiRecorder_->detach();
    keyboardNotes_.fill(0);
    const auto source = std::exchange(recordingSource_, {});
    const auto punch = std::exchange(recordingPunch_, {});
    const auto capture = std::exchange(midiCaptureOptions_, {});
    const auto cycle = std::exchange(midiCycle_, {});
    midiBackups_ = std::move(result.backups);
    auto message = juce::String::fromUTF8("MIDI 입력 정지됨");
    const auto current = snapshot();
    const bool inPlace = punch || capture.overdubClip;
    if ((!inPlace || (!result.interrupted && !result.error)) && source
        && source->generation == current.generation && source->revision == current.revision && !result.commands.commands.empty()) {
        auto planned = planRecordedMidi(*source, std::move(result.commands), capture, punch, cycle);
        if (const auto* error = std::get_if<storage::StoreError>(&planned)) {
            result.error = *error;
        } else {
            auto& recorded = std::get<ImportedRecording>(planned);
            const auto hasEdit = !recorded.edit.commands.empty();
            if (hasEdit && execute(std::move(recorded.edit))) {
                if (onTakesCommitted && !recorded.selections.empty()) onTakesCommitted(recorded.selections);

                message = juce::String::fromUTF8(capture.overdubClip ? "MIDI 덧녹음 등록 완료 · Undo 한 번으로 복원"
                    : punch ? "MIDI 펀치 녹음 등록 완료 · Undo 한 번으로 복원"
                    : cycle ? "MIDI 루프 테이크 등록 완료 · Undo 한 번으로 복원"
                    : "MIDI 노트 등록 완료 · Undo 한 번으로 복원");
            } else if (hasEdit) {
                message = status_;
            }
        }
    }
    if (result.interrupted) message += juce::String::fromUTF8(" · 입력 중단 감지");
    if (result.error) message += juce::String::fromUTF8(" · ") + juce::String(result.error->message);
    changed(message);
    if (!midiBackups_.empty()) exportMidiBackups(folder_.getChildFile(".local/midi"));
}

void DesktopController::importMidiFile(const juce::File& file)
{
    if (busy() || inputActive() || editingLocked()) return;

    const auto source = snapshot();
    const auto start = project::ticksAtSeconds(*source.project, positionSeconds());
    if (!start) {
        changed(juce::String::fromUTF8("재생 위치를 프로젝트 틱으로 변환하지 못했습니다."));
        return;
    }

    busy_ = true;
    changed(juce::String::fromUTF8("MIDI 파일 읽는 중…"));
    io_.addJob([receiver = std::weak_ptr(completion_), source, file, insertAt = *start] {
        auto read = readMidiFile(file, *source.project, insertAt);
        post(receiver, [source, result = std::move(read)](DesktopController& self) mutable {
            self.busy_ = false;
            const auto current = self.snapshot();
            if (source.generation != current.generation || source.revision != current.revision) {
                self.changed(juce::String::fromUTF8("프로젝트가 바뀌었습니다. MIDI 가져오기를 다시 시도해주세요."));
                return;
            }
            if (const auto* failure = std::get_if<storage::StoreError>(&result)) {
                self.changed(failure->message);
                return;
            }

            auto imported = std::make_shared<MidiFileImport>(std::get<MidiFileImport>(std::move(result)));
            const auto applyImport = [reviewReceiver = std::weak_ptr(self.completion_), source, imported](int choice) {
                if (choice != 1 && choice != 2) return;

                const auto completion = reviewReceiver.lock();
                if (!completion || !completion->owner) return;

                auto& controller = *completion->owner;
                const auto latest = controller.snapshot();
                if (latest.generation != source.generation || latest.revision != source.revision
                    || controller.busy() || controller.inputActive() || controller.editingLocked()) {
                    controller.changed(juce::String::fromUTF8("프로젝트 상태가 바뀌었습니다. MIDI 가져오기를 다시 시도해주세요."));
                    return;
                }

                const bool usingFileMap = choice == 2;
                auto commands = std::move(*imported).takeEdit(usingFileMap);
                if (const auto* error = std::get_if<storage::StoreError>(&commands)) {
                    controller.changed(error->message);
                    return;
                }
                if (!controller.execute(std::get<project::Apply>(std::move(commands)))) return;

                auto status = juce::String(static_cast<juce::int64>(imported->trackCount))
                    + juce::String::fromUTF8(usingFileMap ? "개 MIDI 트랙 가져옴 · 파일 시간맵 적용" : "개 MIDI 트랙 가져옴 · 현재 시간맵 유지");
                const auto skipped = imported->skipped - (usingFileMap ? imported->timeEvents : 0);
                if (skipped > 0)
                    status += juce::String::fromUTF8(" · 가져오지 않은 이벤트 ") + juce::String(static_cast<juce::int64>(skipped));
                controller.changed(status);
            };

            const auto* map = std::get_if<project::SetTimeMap>(&imported->timeMap);
            const auto* failure = std::get_if<storage::StoreError>(&imported->timeMap);
            if (!map && !failure) {
                applyImport(1);
                return;
            }

            auto title = juce::String::fromUTF8("MIDI 시간맵 가져오기");
            auto message = juce::String {};
            if (map) {
                const auto& meter = map->meters.front();
                message = juce::String::fromUTF8("파일 시작: ") + juce::String(map->tempo.front().bpm, 2) + " BPM · "
                    + juce::String(meter.numerator) + "/" + juce::String(meter.denominator)
                    + juce::String::fromUTF8("\n템포 ") + juce::String(static_cast<juce::int64>(map->tempo.size()))
                    + juce::String::fromUTF8("개 · 박자표 ") + juce::String(static_cast<juce::int64>(map->meters.size()))
                    + juce::String::fromUTF8("개\n\n파일 시간맵을 사용하면 곡 전체의 템포와 박자표를 바꾸고 MIDI를 곡 시작에 넣습니다."
                        "\n현재 시간맵을 유지하면 MIDI를 현재 재생 위치에 넣습니다.");
            } else {
                title = juce::String::fromUTF8("MIDI 시간맵을 적용할 수 없습니다");
                message = juce::String::fromUTF8(failure->message.c_str());
            }

            auto* dialog = new juce::AlertWindow(title, message,
                map ? juce::MessageBoxIconType::NoIcon : juce::MessageBoxIconType::WarningIcon);
            dialog->addButton(juce::String::fromUTF8("현재 시간맵 유지"), 1, juce::KeyPress(juce::KeyPress::returnKey));
            if (map) dialog->addButton(juce::String::fromUTF8("파일 시간맵 사용"), 2);
            dialog->addButton(juce::String::fromUTF8("취소"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
            dialog->enterModalState(true, juce::ModalCallbackFunction::create(applyImport), true);
        });
    });
}

void DesktopController::exportMidiFile(const juce::File& file, int format)
{
    if (busy() || inputActive() || editingLocked()) return;

    busy_ = true;
    changed(juce::String::fromUTF8("MIDI 파일 저장 중…"));
    const auto source = snapshot();
    io_.addJob([target = std::weak_ptr(completion_), source, file, format] {
        auto result = writeMidiFile(file, *source.project, format);
        post(target, [file, result = std::move(result)](DesktopController& self) {
            self.busy_ = false;
            if (const auto* failure = std::get_if<storage::StoreError>(&result)) self.changed(failure->message);
            else self.changed(juce::String::fromUTF8("MIDI 내보내기 완료 · ") + file.getFileName());
        });
    });
}

void DesktopController::exportMidiBackups(const juce::File& folder)
{
    if (busy() || midiBackups_.empty()) return;
    busy_ = true;
    const auto report = status_;
    const auto backups = midiBackups_;
    io_.addJob([owner = std::weak_ptr(completion_), folder, backups, report] {
        std::optional<juce::String> error;
        try {
            const auto path = std::filesystem::u8path(folder.getFullPathName().toStdString());
            storage::detail::ensureDirectory(path); storage::detail::ensureDirectory(path / "staging");
            for (const auto& backup : backups)
                storage::detail::atomicWrite(path / "staging", path / (backup.id + ".mid"), { backup.bytes.data(), backup.bytes.size() });
        } catch (const std::exception& failure) { error = juce::String::fromUTF8(failure.what()); }
        post(owner, [error, backups, folder, report](DesktopController& self) {
            self.busy_ = false;
            if (error) { self.changed(report + juce::String::fromUTF8(" · 원본 내보내기 실패. 메모리에 보존 중이며 다시 내보낼 수 있습니다: ") + *error); return; }
            if (!self.midiBackups_.empty() && self.midiBackups_.front().id == backups.front().id) self.midiBackups_.clear();
            self.changed(report + juce::String::fromUTF8(" · MIDI 원본: ") + folder.getFullPathName());
        });
    });
}

}
