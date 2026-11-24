#include "MidiWorkflow.h"
#include "project/PunchEdit.h"
#include "project/TakeEdit.h"
#include "engine/MidiRecording.h"
#include "plugins/PluginCatalogue.h"
#include "render/RenderJob.h"
#include "storage/JuceFilePath.h"
#include "storage/RecoveryStore.h"

#include <atomic>
#include <array>
#include <chrono>
#include <cmath>
#include <thread>

namespace ayotbi::desktop::testing {
namespace {
namespace te = tracktion::engine;
void require(bool condition, const std::string& message) { if (!condition) throw std::runtime_error(message); }
template <typename T> T stored(storage::StoreResult<T> result)
{
    if (const auto* error = std::get_if<storage::StoreError>(&result)) throw std::runtime_error(error->code + ": " + error->message);
    return std::get<T>(std::move(result));
}
class Behaviour final : public te::EngineBehaviour {
public:
    bool autoInitialiseDeviceManager() override { return false; }
    bool shouldOpenAudioInputByDefault() override { return false; }
    bool addSystemAudioIODeviceTypes() override { return false; }
};
class Properties final : public te::PropertyStorage {
public:
    explicit Properties(juce::File folder) : PropertyStorage("AyotbiMidiTest"), folder_(std::move(folder)) {}
    juce::File getAppCacheFolder() override { return folder_; }
    juce::File getAppPrefsFolder() override { return folder_; }
private:
    juce::File folder_;
};

juce::AudioBuffer<float> render(te::Edit& edit, const juce::File& file)
{
    te::Renderer::Parameters parameters(edit);
    parameters.destFile = file; parameters.audioFormat = edit.engine.getAudioFileFormatManager().getWavFormat();
    parameters.bitDepth = 24; parameters.sampleRateForAudio = 48000; parameters.blockSizeForAudio = 128;
    parameters.time = { tracktion::TimePosition::fromSeconds(0), tracktion::TimePosition::fromSeconds(2) };
    parameters.tracksToDo = te::toBitSet(te::getAllTracks(edit)); parameters.usePlugins = true; parameters.useMasterPlugins = true;
    parameters.canRenderInMono = false;
    te::Edit::ScopedRenderStatus rendering(edit, true);
    te::Renderer::RenderTask task("MIDI playback", parameters, nullptr, nullptr);
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 10000;
    while (task.runJob() == juce::ThreadPoolJob::jobNeedsRunningAgain) {
        require(task.errorMessage.isEmpty() && juce::Time::getMillisecondCounterHiRes() < deadline, "MIDI render failed or timed out");
        juce::Thread::sleep(1);
    }
    require(task.errorMessage.isEmpty(), task.errorMessage.toStdString());
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(file.createInputStream().release(), true));
    require(reader && reader->lengthInSamples == 96000, "MIDI render length differs");
    juce::AudioBuffer<float> audio(2, 96000);
    require(reader->read(&audio, 0, 96000, 0, true, true), "Cannot read MIDI render");
    for (int channel = 0; channel < 2; ++channel) for (int sample = 0; sample < 96000; ++sample)
        require(std::isfinite(audio.getSample(channel, sample)), "MIDI render contains a non-finite sample");
    return audio;
}

class MidiWorkflow final : public juce::Timer {
public:
    explicit MidiWorkflow(std::function<void(bool, juce::String)> completion) : completion_(std::move(completion))
    {
        try { prepare(); startTimerHz(100); }
        catch (const std::exception& error) { juce::MessageManager::callAsync([this, report = juce::String::fromUTF8(error.what())] { completion_(false, report); }); }
    }
    ~MidiWorkflow() override
    {
        stopTimer(); stopAudio(); recorder_.reset(); session_.reset(); engine_.reset(); folder_.deleteRecursively();
    }
private:
    te::Edit& edit() { return dynamic_cast<engine::TracktionProjectRuntime&>(session_->runtime()).edit(); }
    void stopAudio() { stopping_.store(true); if (audio_.joinable()) audio_.join(); }
    void prepare()
    {
        require(folder_.createDirectory().wasOk(), "Cannot create MIDI test folder");
        const auto descriptions = stored(plugins::scanPlugin(plugins::bundledSine()));
        require(descriptions.size() == 1 && descriptions.front().isInstrument, "Bundled synth scan failed");
        auto relocated = descriptions.front(); relocated.fileOrIdentifier = "/another-machine/Ayotbi Sine.vst3";
        const auto identity = plugins::pluginIdentity(descriptions.front());
        require(plugins::pluginIdentity(relocated) == identity, "Plugin identity depends on installation path");
        const auto catalogue = folder_.getChildFile("plugins/catalogue.xml");
        stored(plugins::saveCatalogue(catalogue, descriptions)); stored(plugins::saveCatalogue(catalogue, { relocated }));
        const auto loaded = stored(plugins::loadCatalogue(catalogue));
        require(loaded.size() == 1 && loaded.front().fileOrIdentifier == relocated.fileOrIdentifier, "Rescan did not replace the catalogue path atomically");
        const auto invalid = folder_.getChildFile("invalid.xml"); require(invalid.replaceWithText("<broken"), "Cannot write invalid catalogue");
        require(std::holds_alternative<storage::StoreError>(plugins::loadCatalogue(invalid)), "Malformed catalogue was silently accepted");
        require(std::holds_alternative<storage::StoreError>(plugins::scanPlugin(folder_.getChildFile("missing.vst3"))), "Missing plugin was accepted");

        engine_ = std::make_unique<te::Engine>(std::make_unique<Properties>(folder_.getChildFile("engine")), nullptr, std::make_unique<Behaviour>());
        engine_->getPropertyStorage().setProperty(te::SettingID::hasEnabledMidiDefaultDevs, true);
        engine_->getPluginManager().knownPluginList.addType(descriptions.front());
        registry_.emplace(identity, descriptions.front());
        auto& hosted = engine_->getDeviceManager().getHostedAudioDeviceInterface();
        te::HostedAudioDeviceInterface::Parameters parameters;
        parameters.sampleRate = 48000; parameters.blockSize = 256; parameters.inputChannels = 0; parameters.outputChannels = 2;
        hosted.initialise(parameters); hosted.prepareToPlay(48000, 256);
        require(engine_->getDeviceManager().deviceManager.getCurrentAudioDeviceType() == "Hosted Device", "MIDI test opened a physical audio driver");
        project::Project project; project.id = "midi-workflow"; project.name = "MIDI Workflow";
        project::Track track; track.kind = project::TrackKind::midi; track.name = "Sine"; track.pluginChain = { "instrument" };
        project.tracks.emplace("midi", track); project.trackOrder = { "midi" };
        project::Plugin plugin; plugin.identifier = identity; project.plugins.emplace("instrument", plugin);
        project::Route route; route.sourceTrackId = "midi"; project.routes.emplace("output", route);
        model_ = project;
        session_ = std::make_unique<session::ProjectSession>(project, "midi-generation", [this](const project::ProjectSnapshot& source)
            -> storage::StoreResult<std::unique_ptr<session::ProjectRuntime>> {
            return std::unique_ptr<session::ProjectRuntime>(std::make_unique<engine::TracktionProjectRuntime>(*engine_, source, store_, registry_));
        });
        recorder_ = std::make_unique<engine::MidiRecording>(*engine_);
        recorder_->onFinished = [this](engine::MidiRecordingResult result) { result_ = std::move(result); };
        auto& devices = engine_->getDeviceManager(); devices.dispatchPendingMidiUpdates(); devices.dispatchPendingUpdates();
        for (auto& input : devices.getMidiInDevices()) if (te::HostedAudioDeviceInterface::isHostedMidiInputDevice(*input)) inputId_ = input->getDeviceID();
        require(inputId_.isNotEmpty(), "Hosted MIDI input missing");
        require(recorder_->start(edit(), session_->editor().snapshot(), inputId_, "absent", true).failed(), "Missing MIDI track accepted");
        startTake(true);
        prepareNextAudio();
    }
    void startTake(bool record)
    {
        result_.reset(); stopped_ = false; injection_.store(-1); outputPeak_.store(0);
        edit().getTransport().setPosition(tracktion::TimePosition::fromSeconds(0));
        const auto countIn = phase_ == 0 ? engine::RecordingCountIn::twoBars : engine::RecordingCountIn::off;
        const auto stopAt = phase_ == 5 ? std::optional(0.4) : std::nullopt;
        const auto cycle = phase_ == loopPhase ? std::optional(tracktion::TimeRange {
            tracktion::TimePosition::fromSeconds(0), tracktion::TimePosition::fromSeconds(2) }) : std::nullopt;
        const auto started = recorder_->start(edit(), session_->editor().snapshot(), inputId_, "midi", record, countIn, stopAt, cycle);
        require(started.wasOk(), started.getErrorMessage().toStdString());
        if (phase_ == 0) require(edit().getNumCountInBeats() == 8, "MIDI recording did not configure two count-in bars");
    }
    void publishAndRender(const engine::MidiRecordingResult& result)
    {
        require(!result.error && result.commands.commands.size() == 2 && result.backups.size() == 1, "MIDI recording did not produce a pattern, clip and backup");
        const auto applied = session_->execute({ "publish", "midi-generation", 0, result.commands });
        require(applied.accepted, "MIDI publication failed");
        const auto source = session_->editor().snapshot();
        require(source.project->patterns.size() == 1 && source.project->midiClips.size() == 1, "MIDI publication differs");
        const auto& pattern = source.project->patterns.begin()->second;
        const auto& notes = pattern.notes;
        bool pedalDown = false, pedalUp = false, bend = false;
        for (const auto& [id, event] : pattern.controls) {
            (void)id;
            pedalDown |= event.controller == 64 && event.value == 127;
            pedalUp |= event.controller == 64 && event.value == 0;
            bend |= event.controller == -1 && event.value == 12000;
        }
        require(source.project->schemaVersion == 2 && pedalDown && pedalUp && bend, "Recording dropped expression events");
        auto* runtimeClip = dynamic_cast<te::MidiClip*>(te::getAudioTracks(edit()).getFirst()->getClips().getFirst());
        require(runtimeClip != nullptr, "Expression playback clip missing");
        const auto sequence = runtimeClip->getSequence().exportToPlaybackMidiSequence(*runtimeClip, te::MidiList::TimeBase::beatsRaw, false);
        bool runtimePedal = false, runtimeBend = false;
        for (int index = 0; index < sequence.getNumEvents(); ++index) {
            const auto& message = sequence.getEventPointer(index)->message;
            runtimePedal |= message.isController() && message.getControllerNumber() == 64 && message.getControllerValue() == 127;
            runtimeBend |= message.isPitchWheel() && message.getPitchWheelValue() == 12000;
        }
        require(runtimePedal && runtimeBend, "Project runtime dropped CC or pitch bend");
        require(notes.size() == 1 && notes.begin()->second.pitch == 60 && notes.begin()->second.velocity == 83, "MIDI pitch or velocity changed");
        const auto expectedLength = std::llround((30.0 * 256 + 231 - 37) / 48000 * 1920);
        require(std::abs(notes.begin()->second.length.value - expectedLength) <= 1,
            "MIDI sample offsets lost: expected ticks " + std::to_string(expectedLength) + ", got " + std::to_string(notes.begin()->second.length.value));
        const auto baseline = render(edit(), folder_.getChildFile("recorded.wav"));
        require(baseline.getMagnitude(0, 96000) > 0.01f && baseline.getMagnitude(72000, 24000) < 0.00001f, "Recorded MIDI did not play or release");
        auto capture = stored(storage::captureProjectSnapshot(session_->editor(), dynamic_cast<engine::TracktionProjectRuntime&>(session_->runtime()).pluginSnapshots()));
        stored(storage::saveProjectSnapshot(capture, source, store_, {}));
        const auto saved = stored(store_.load());
        require(saved.project.patterns.begin()->second.controls == pattern.controls, "Save lost recorded MIDI controls");
        require(saved.project.plugins.at("instrument").identifier == registry_.begin()->first && saved.project.plugins.at("instrument").stateHash.has_value(), "Portable synth state was not saved");
        require(session_->execute({ "undo", "midi-generation", 1, project::Undo {} }).accepted && *session_->editor().snapshot().project == model_, "MIDI recording did not undo in one step");
        const auto silence = render(edit(), folder_.getChildFile("undo.wav"));
        require(silence.getMagnitude(0, 96000) < 0.00001f, "MIDI Undo did not remove audible notes");
        stored(session_->open(saved.project, "reloaded"));
        const auto restored = render(edit(), folder_.getChildFile("restored.wav"));
        double difference = 0;
        for (int channel = 0; channel < 2; ++channel) for (int sample = 0; sample < 96000; ++sample)
            difference = std::max(difference, std::abs(static_cast<double>(baseline.getSample(channel, sample) - restored.getSample(channel, sample))));
        require(difference < 0.00001, "Saved/reopened MIDI instrument output differs");
        stored(session_->open(model_, "live-again"));
    }
    void timerCallback() override
    {
        try {
            require(juce::Time::getMillisecondCounterHiRes() - began_ < 32000, "MIDI workflow exceeded deadline");
            if (phase_ == 3) {
                if (blocks_.load() - stoppedAt_ < 20) return;
                require(lastPeak_.load() < 0.00001f, "Held MIDI note remained audible after disconnect/panic");
                phase_ = 4; startTake(true); return;
            }
            const auto& transport = edit().getTransport();
            if (phase_ == 0 && transport.isPlaying() && transport.getPosition().inSeconds() < 0.0)
                observedCountIn_ = true;
            if (injection_.load() == -1 && transport.isPlaying() && (phase_ != 0 || transport.getPosition().inSeconds() >= 0.0)) {
                if (phase_ == retrospectivePhase) {
                    require(recorder_->canRecoverPerformance(), "Monitoring is not ready for retrospective input");
                    require(recorder_->recoverPerformance(session_->editor().snapshot()).failed() && recorder_->canRecoverPerformance(),
                        "An empty monitoring session inherited a previous take or stopped the input");
                }
                injection_.store(phase_);
            }
            const int stopFrame = phase_ == loopPhase ? 825 : phase_ == 2 ? 50 : 100;
            if (phase_ != 5 && !stopped_ && observedInjection_.load() == phase_ && injection_.load() >= 0 && frame_.load() >= stopFrame) {
                if (phase_ == 0 || phase_ == 1) {
                    const auto progress = stored(recorder_->recoveryBackup()); require(progress.has_value(), "Ongoing MIDI recovery is missing");
                    storage::RecoveryRecord checkpoint; checkpoint.source = session_->editor().snapshot(); checkpoint.kind = storage::RecoveryKind::midiTake;
                    checkpoint.midi = storage::RecoveryMidi { progress->id, "midi", recorder_->recoveryPosition(), progress->bytes };
                    storage::RecoveryStore recovery(folder_.getChildFile("song").getFullPathName().toStdString());
                    const auto restored = stored(recovery.midi(stored(recovery.save(checkpoint)).sequence));
                    require(restored.bytes == progress->bytes && restored.trackId == "midi", "SQLite recovery changed ongoing MIDI bytes");
                    juce::MemoryInputStream stream(restored.bytes.data(), restored.bytes.size(), false); juce::MidiFile file;
                    require(file.readFrom(stream) && file.getNumTracks() == 1, "Ongoing MIDI recovery cannot be reopened");
                    bool note = false, pedal = false, sysex = false;
                    for (int index = 0; index < file.getTrack(0)->getNumEvents(); ++index) {
                        const auto& message = file.getTrack(0)->getEventPointer(index)->message;
                        note |= message.isNoteOn() && message.getNoteNumber() == 60 && message.getVelocity() == 83;
                        pedal |= message.isController() && message.getControllerNumber() == 64; sysex |= message.isSysEx();
                    }
                    require(note && (phase_ == 0 || (pedal && sysex)), "Ongoing MIDI recovery dropped note/CC/SysEx input");
                }
                stopped_ = true;
                if (phase_ == retrospectivePhase) {
                    const auto current = session_->editor().snapshot();
                    auto otherSong = current;
                    otherSong.generation = "previous-song";
                    require(recorder_->recoverPerformance(otherSong).failed(), "A different project consumed the monitored MIDI");
                    require(recorder_->recoverPerformance(current).wasOk(), "Cannot recover the current monitored performance");
                    require(recorder_->recoverPerformance(current).failed(), "The same performance was recovered twice");
                } else if (phase_ == 2) {
                    engine_->getDeviceManager().findMidiInputDeviceForID(inputId_)->setEnabled(false);
                } else {
                    recorder_->stop();
                    if (phase_ == loopPhase) recorder_->stop();
                }
            }
            if (!result_) return;
            auto result = std::move(*result_); result_.reset(); recorder_->detach();
            require(outputPeak_.load() > 0.01f, "Live MIDI monitoring emitted silence");
            if (phase_ == 0) {
                require(observedCountIn_, "MIDI recording began without the count-in");
                stopAudio(); publishAndRender(result); phase_ = 1;
                // Restart the same real-time driver after the offline/save checks.
                stopping_.store(false); prepareNextAudio(); startTake(true);
            } else if (phase_ == 1) {
                require(result.error && result.error->code == "midi_events_unsupported" && result.commands.commands.empty() && result.backups.size() == 1, "Unsupported MIDI was silently discarded");
                const auto& bytes = result.backups.front().bytes;
                juce::MemoryInputStream input(bytes.data(), bytes.size(), false); juce::MidiFile file;
                require(file.readFrom(input) && file.getNumTracks() == 1, "Full MIDI backup is unreadable");
                bool sustain = false;
                for (int index = 0; index < file.getTrack(0)->getNumEvents(); ++index) {
                    const auto& message = file.getTrack(0)->getEventPointer(index)->message;
                    sustain |= message.isController() && message.getControllerNumber() == 64 && message.getControllerValue() == 127;
                }
                require(sustain, "Full MIDI backup lost pedal events"); phase_ = 2; startTake(false);
            } else if (phase_ == 4) {
                require(result.error && result.error->code == "midi_recovery_overflow" && result.commands.commands.empty() && !result.backups.empty(), "Oversized MIDI input was silently lost or published");
                const auto& bytes = result.backups.front().bytes; juce::MemoryInputStream stream(bytes.data(), bytes.size(), false); juce::MidiFile file;
                require(file.readFrom(stream), "Oversized MIDI original backup is unreadable"); bool retained = false;
                for (int index = 0; index < file.getTrack(0)->getNumEvents(); ++index) {
                    const auto& message = file.getTrack(0)->getEventPointer(index)->message; retained |= message.isSysEx() && message.getSysExDataSize() == 1500;
                }
                require(retained, "Bounded recovery failure discarded the native original SysEx");
                phase_ = 5;
                startTake(true);
                return;
            } else if (phase_ == 5) {
                verifyPunch(result);
                phase_ = retrospectivePhase;
                startTake(false);
                return;
            } else if (phase_ == retrospectivePhase) {
                stopAudio();
                verifyRecoveredPerformance(result);
                prepareDrumKit();
                phase_ = 6;
                stopping_.store(false);
                prepareNextAudio();
                startTake(true);
                return;
            } else if (phase_ == 6) {
                stopAudio();
                require(!result.error && result.commands.commands.size() == 2, "Drum beat did not produce notes and a clip");
                require(session_->execute({ "record-kit", "pad-input", 0, result.commands }).accepted, "Cannot publish recorded kit");
                const auto beat = session_->editor().snapshot();
                std::set<int> notes;
                for (const auto& [id, note] : beat.project->patterns.begin()->second.notes) notes.insert(note.pitch);
                require(notes == std::set<int> { 36, 38 } && beat.project->midiClips.size() == 1,
                    "Recording lost one of the two drum pad pitches");
                verifyPackedPadRecording(beat);
                require(session_->execute({ "undo-beat", "pad-input", 1, project::Undo {} }).accepted
                    && session_->editor().snapshot().project->midiClips.empty(), "One undo did not restore the empty drum track");
                phase_ = loopPhase;
                stopping_.store(false);
                prepareNextAudio();
                startTake(true);
                return;
            } else if (phase_ == loopPhase) {
                require(!result.error && !result.interrupted && result.commands.commands.size() == 6 && result.backups.size() == 1,
                    result.error ? result.error->message : "Loop did not retain three ordered MIDI passes");
                for (std::size_t pass = 0; pass < 3; ++pass) {
                    const auto& pattern = std::get<project::Put<project::Pattern>>(result.commands.commands[2 * pass]).value;
                    const auto& clip = std::get<project::Put<project::MidiClip>>(result.commands.commands[2 * pass + 1]).value;
                    const int pitch = 36 + static_cast<int>(pass) * 2;
                    require(pattern.notes.size() == 1 && pattern.notes.begin()->second.pitch == pitch && clip.position.value == 0
                        && clip.length == pattern.length, "MIDI note was assigned to the wrong loop pass");
                    require(pass < 2 ? clip.length.value == 3840 : clip.length.value > 400 && clip.length.value < 1400,
                        "A complete or partial MIDI pass has the wrong duration");
                }
                stopAudio();
                auto commands = result.commands;
                const auto take = project::groupMidiCycle(commands, { {}, { 3840 } }, "cycle-group");
                const auto before = session_->editor().snapshot();
                require(take && take->group && session_->execute({
                    "capture-cycle", before.generation, before.revision, std::move(commands) }).accepted,
                    "Three MIDI passes did not produce one take group");
                const auto recorded = session_->editor().snapshot();
                const auto& group = recorded.project->takeGroups.at("cycle-group");
                require(group.takeOrder.size() == 3 && group.sections.front().takeId == group.takeOrder[1],
                    "The default MIDI comp did not select the last complete pass");
                const auto selected = project::planTakeEdit(*recorded.project,
                    project::UseWholeTake { "cycle-group", group.takeOrder[0] });
                require(std::holds_alternative<project::Apply>(selected) && session_->execute({
                    "other-cycle-pass", recorded.generation, recorded.revision, std::get<project::Apply>(selected) }).accepted,
                    "An original MIDI recording pass could not be selected");

                const auto chosen = session_->editor().snapshot();
                const auto active = chosen.project->takeGroups.at("cycle-group").sections.front().takeId;
                require(active == group.takeOrder[0], "The chosen recording pass was not activated");
                const auto saved = stored(store_.save(chosen, stored(store_.load()).documentHash));
                const auto reopened = stored(store_.load());
                require(reopened.documentHash == saved.documentHash && reopened.project == *chosen.project,
                    "Reopening lost the selected pass, partial take, or MIDI events");
                const auto& clip = group.midiTakes.at(active);
                const auto note = recorded.project->patterns.at(clip.patternId).notes.begin()->second;
                const auto noteFrame = static_cast<int>(std::llround(project::secondsAtTicks(reopened.project, note.position) * 48000));
                project::RenderSettings settings;
                settings.endSeconds = 2.0;
                std::atomic<float> progress { 0 };
                const auto output = stored(ayotbi::render::exportProject(folder_.getChildFile("song"), saved.documentHash,
                    {}, settings, folder_, {}, progress));
                juce::WavAudioFormat wav;
                std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(output.listeningFile().createInputStream().release(), true));
                juce::AudioBuffer<float> heard(2, 96000);
                require(reader && reader->read(&heard, 0, heard.getNumSamples(), 0, true, true),
                    "Cannot read the selected MIDI pass audio");
                require(noteFrame >= 0 && noteFrame + 3000 < heard.getNumSamples()
                    && heard.findMinMax(0, noteFrame, 3000).getEnd() > 0.05f, "The selected raw kick pass was not audible");
                require(session_->execute({ "undo-pass-select", chosen.generation, chosen.revision, project::Undo {} }).accepted
                    && session_->execute({ "undo-cycle", chosen.generation, chosen.revision + 1, project::Undo {} }).accepted
                    && *session_->editor().snapshot().project == *before.project, "The MIDI take group was not an atomic undo step");
                stopTimer();
                completion_(true, "MIDI recording, recovery, hosted punch, retrospective performance, two-pad drum performance, and three loop passes passed");
                return;
            } else {
                require(result.interrupted && result.backups.empty(), "Disconnected monitoring did not stop without recording");
                phase_ = 3; stoppedAt_ = blocks_.load();
            }
        } catch (const std::exception& failure) { stopTimer(); stopAudio(); completion_(false, juce::String::fromUTF8(failure.what())); }
    }
    void verifyRecoveredPerformance(const engine::MidiRecordingResult& result)
    {
        require(!result.error && !result.interrupted && result.backups.size() == 1, "Missing retrospective MIDI source");
        const auto before = session_->editor().snapshot();
        require(session_->execute({ "restore-monitor", before.generation, before.revision, result.commands }).accepted,
            "The monitored notes could not be applied");
        const auto after = session_->editor().snapshot();
        require(after.project->midiClips.size() == before.project->midiClips.size() + 1, "Recovery did not create a separate clip");
        const auto clip = std::ranges::find_if(after.project->midiClips, [&](const auto& item) { return !before.project->midiClips.contains(item.first); });
        const auto& pattern = after.project->patterns.at(clip->second.patternId);
        require(clip->second.trackId == "midi" && clip->second.position.value > 0
            && pattern.notes.size() == 2 && pattern.controls.size() == 1, "Recovery lost timing, held notes or controllers");
        const auto note = std::ranges::find_if(pattern.notes, [](const auto& item) { return item.second.pitch == 60; });
        require(note != pattern.notes.end() && note->second.velocity == 83 && note->second.length.value > 0,
            "Recovery changed a completed note");
        storage::ProjectStore portable(storage::filePath(folder_.getChildFile("retrospective-song")));
        auto capture = stored(storage::captureProjectSnapshot(session_->editor(),
            dynamic_cast<engine::TracktionProjectRuntime&>(session_->runtime()).pluginSnapshots()));
        stored(storage::saveProjectSnapshot(capture, after, portable, {}));
        const auto reopened = stored(portable.load());
        require(reopened.project.midiClips.at(clip->first) == clip->second
            && reopened.project.patterns.at(clip->second.patternId) == pattern, "Reopening changed the recovered performance");
        require(session_->execute({ "undo-monitor", after.generation, after.revision, project::Undo {} }).accepted
            && *session_->editor().snapshot().project == *before.project, "Retrospective MIDI did not undo atomically");

        stored(session_->open(reopened.project, "monitor-reopened"));
        const auto mix = render(edit(), folder_.getChildFile("retrospective.wav"));
        require(mix.getMagnitude(0, mix.getNumSamples()) > 0.01f, "Reopened retrospective performance rendered silence");
    }

    void verifyPunch(const engine::MidiRecordingResult& result)
    {
        require(!result.error && !result.interrupted && result.commands.commands.size() == 2 && result.backups.size() == 1,
            "MIDI punch did not auto-stop and retain its backup");
        auto original = model_;
        original.patterns.emplace("prior-pattern", project::Pattern { { 1920 }, { { "prior-note", { {}, { 1920 }, 52, 80 } } } });
        original.midiClips.emplace("prior", project::MidiClip { "midi", "prior-pattern", {}, {}, { 1920 } });
        project::Editor editor(original, "midi-punch");
        auto plan = project::planPunchRecording(original, "midi", { { 240 }, { 768 } }, result.commands, [] { return "prior-tail"; });
        require(std::holds_alternative<project::Apply>(plan)
            && editor.execute({ "apply-punch", "midi-punch", 0, std::get<project::Apply>(std::move(plan)) }).accepted, "MIDI punch could not be applied");

        const auto& project = *editor.snapshot().project;
        const auto& tail = project.midiClips.at("prior-tail");
        require(project.midiClips.at("prior").length.value == 240 && tail.position.value == 768
            && tail.sourceOffset.value == 768 && tail.length.value == 1152, "MIDI punch changed the prior material outside its range");
        const auto recorded = std::find_if(project.midiClips.begin(), project.midiClips.end(), [](const auto& entry) {
            return entry.second.position.value == 240;
        });
        require(recorded != project.midiClips.end() && recorded->second.length.value == 528, "MIDI punch clip extends beyond the intended bounds");
        const auto& pattern = project.patterns.at(recorded->second.patternId);
        require(pattern.notes.size() == 2 && std::count_if(pattern.notes.begin(), pattern.notes.end(), [&](const auto& entry) {
            return entry.second.position.value + entry.second.length.value <= recorded->second.sourceOffset.value;
        }) == 1, "MIDI punch did not preserve an out-of-range note in the original source window");
        require(editor.execute({ "undo-punch", "midi-punch", 1, project::Undo {} }).accepted
            && *editor.snapshot().project == original, "MIDI punch Undo did not restore the prior arrangement");
    }

    void prepareDrumKit()
    {
        auto model = model_;
        model.schemaVersion = project::drumPadProjectSchema;
        model.plugins.clear();
        auto& track = model.tracks.at("midi");
        track.pluginChain.clear();

        juce::WavAudioFormat wav;
        for (int pitch : { 36, 38 }) {
            const auto file = folder_.getChildFile("pad-" + juce::String(pitch) + ".wav");
            std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(file.createOutputStream().release(), 48000, 1, 24, {}, 0));
            require(writer != nullptr, "Cannot create drum fixture");
            juce::AudioBuffer<float> audio(1, 4096);
            juce::FloatVectorOperations::fill(audio.getWritePointer(0), pitch == 36 ? 0.25f : -0.25f, audio.getNumSamples());
            require(writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples()), "Cannot write drum fixture");
            writer.reset();
            const auto hash = stored(store_.importContent(storage::ContentKind::audio, file.getFullPathName().toStdString()));
            model.assets.emplace(hash, project::AudioAsset { 48000, 1, { 4096 } });
            track.drumPads.emplace(pitch, project::PadSample { hash, file.getFileNameWithoutExtension().toStdString() });
        }
        stored(session_->open(model, "pad-input"));
    }

    void verifyPackedPadRecording(const project::ProjectSnapshot& beat)
    {
        const auto saved = stored(store_.save(beat, stored(store_.load()).documentHash));
        const auto portable = folder_.getChildFile("portable-kit");
        stored(store_.pack(portable.getFullPathName().toStdString(), saved.documentHash));
        const auto reopened = stored(storage::ProjectStore(portable.getFullPathName().toStdString()).load());
        require(reopened.project == *beat.project, "Packing lost the recorded notes or pad assignments");

        project::RenderSettings settings;
        settings.endSeconds = 1.0;
        settings.stems = { "midi" };
        std::atomic<float> progress { 0 };
        const auto output = stored(ayotbi::render::exportProject(portable, saved.documentHash, {}, settings, folder_, [] { return false; }, progress));
        const auto& clip = reopened.project.midiClips.begin()->second;
        const auto& notes = reopened.project.patterns.at(clip.patternId).notes;
        juce::WavAudioFormat wav;
        for (const auto* name : { "mix.wav", "stem-midi.wav" }) {
            std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(output.folder.getChildFile(name).createInputStream().release(), true));
            require(reader && reader->lengthInSamples == 48000, "Cannot read the recorded kit render");
            juce::AudioBuffer<float> audio(2, 48000);
            require(reader->read(&audio, 0, 48000, 0, true, true), "Cannot decode the recorded kit");
            for (const auto& [id, note] : notes) {
                const project::Ticks tick { clip.position.value + note.position.value - clip.sourceOffset.value };
                const auto frame = static_cast<int>(std::llround(project::secondsAtTicks(reopened.project, tick) * 48000));
                require(frame >= 0 && frame + 7200 < audio.getNumSamples(), "Recorded drum note is outside the test range");
                const float polarity = note.pitch == 36 ? 1.0f : -1.0f;
                require(audio.getSample(0, frame + 2400) * polarity > 0.05f && audio.getMagnitude(0, frame + 6000, 1200) < 0.001f,
                    std::string("Wrong pad or note-off tail after packing in ") + name);
            }
        }
    }

    void prepareNextAudio()
    {
        auto& hosted = engine_->getDeviceManager().getHostedAudioDeviceInterface();
        audio_ = std::thread([this, &hosted] {
            juce::AudioBuffer<float> audio(2, 256); juce::MidiBuffer midi;
            auto next = std::chrono::steady_clock::now(); int frame = 0, observed = -1;
            while (!stopping_.load()) {
                const int injection = injection_.load(); if (injection != observed) { observed = injection; frame = 0; }
                audio.clear(); midi.clear();
                if (injection == loopPhase) {
                    const auto pass = frame / 375;
                    const auto offset = frame % 375;
                    const auto pitch = 36 + pass * 2;
                    if (offset == 30) midi.addEvent(juce::MidiMessage::noteOn(1, pitch, static_cast<juce::uint8>(104)), 19);
                    if (offset == 40) midi.addEvent(juce::MidiMessage::noteOff(1, pitch), 26);
                } else if (injection == 6) {
                    if (frame == 16) midi.addEvent(juce::MidiMessage::noteOn(1, 36, static_cast<juce::uint8>(120)), 0);
                    if (frame == 20) midi.addEvent(juce::MidiMessage::noteOff(1, 36), 0);
                    if (frame == 60) midi.addEvent(juce::MidiMessage::noteOn(1, 38, static_cast<juce::uint8>(120)), 0);
                    if (frame == 64) midi.addEvent(juce::MidiMessage::noteOff(1, 38), 0);
                } else if (injection >= 0) {
                    if (injection == 5 && frame == 4) midi.addEvent(juce::MidiMessage::noteOn(1, 65, static_cast<juce::uint8>(70)), 0);
                    if (injection == 5 && frame == 12) midi.addEvent(juce::MidiMessage::noteOff(1, 65), 0);
                    if (injection == retrospectivePhase && frame == 40) midi.addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), 96);
                    if (injection == retrospectivePhase && frame == 80) midi.addEvent(juce::MidiMessage::noteOn(1, 66, static_cast<juce::uint8>(71)), 16);
                    if (frame == 30) midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(83)), 37);
                    if (frame == 12 && injection == 0) midi.addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), 20);
                    if (frame == 25 && injection == 0) midi.addEvent(juce::MidiMessage::pitchWheel(1, 12000), 60);
                    if (frame == 55 && injection == 0) midi.addEvent(juce::MidiMessage::controllerEvent(1, 64, 0), 120);
                    if (frame == 40 && injection == 1) midi.addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), 100);
                    if (frame == 45 && injection == 1) { const unsigned char data[] { 0x7d, 1, 2 }; midi.addEvent(juce::MidiMessage::createSysExMessage(data, 3), 80); }
                    if (frame == 40 && injection == 4) { std::array<unsigned char, 1500> data {}; data[0] = 0x7d; midi.addEvent(juce::MidiMessage::createSysExMessage(data.data(), static_cast<int>(data.size())), 80); }
                    if (frame == 60 && injection != 2) midi.addEvent(juce::MidiMessage::noteOff(1, 60), 231);
                }
                hosted.processBlock(audio, midi); outputPeak_.store(std::max(outputPeak_.load(), audio.getMagnitude(0, 256)));
                lastPeak_.store(audio.getMagnitude(0, 256)); frame_.store(++frame); observedInjection_.store(injection); blocks_.fetch_add(1);
                next += std::chrono::microseconds(5333); std::this_thread::sleep_until(next);
            }
        });
    }
    std::function<void(bool, juce::String)> completion_;
    juce::File folder_ = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("ayotbi-midi-" + juce::Uuid().toString());
    storage::ProjectStore store_ { std::filesystem::u8path(folder_.getChildFile("song").getFullPathName().toStdString()) };
    std::unique_ptr<te::Engine> engine_;
    engine::PluginRegistry registry_;
    std::unique_ptr<session::ProjectSession> session_;
    std::unique_ptr<engine::MidiRecording> recorder_;
    project::Project model_;
    juce::String inputId_;
    std::optional<engine::MidiRecordingResult> result_;
    std::thread audio_;
    std::atomic_bool stopping_ { false };
    std::atomic<int> injection_ { -1 }, observedInjection_ { -1 }, frame_ { 0 }, blocks_ { 0 };
    std::atomic<float> outputPeak_ { 0 }, lastPeak_ { 0 };
    double began_ = juce::Time::getMillisecondCounterHiRes();
    static constexpr int retrospectivePhase = 7;
    static constexpr int loopPhase = 8;
    int phase_ = 0, stoppedAt_ = 0;
    bool observedCountIn_ = false;
    bool stopped_ = false;
};
}

std::unique_ptr<juce::Timer> startMidiWorkflow(std::function<void(bool, juce::String)> completion) { return std::make_unique<MidiWorkflow>(std::move(completion)); }
}
