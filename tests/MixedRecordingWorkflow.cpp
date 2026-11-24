#include "MixedRecordingWorkflow.h"

#include "desktop/DesktopController.h"
#include "plugins/PluginCatalogue.h"

#include <atomic>
#include <chrono>
#include <thread>

namespace ayotbi::desktop::testing {
namespace te = tracktion::engine;

struct MixedRecordingWorkflowAccess {
    static te::HostedAudioDeviceInterface& host(DesktopController& controller)
    {
        auto& engine = *controller.engine_;
        auto& devices = engine.getDeviceManager();
        auto& host = devices.getHostedAudioDeviceInterface();
        te::HostedAudioDeviceInterface::Parameters settings;
        settings.sampleRate = 48000;
        settings.blockSize = 256;
        settings.inputChannels = 1;
        settings.outputChannels = 2;
        host.initialise(settings);
        host.prepareToPlay(48000, 256);
        devices.dispatchPendingMidiUpdates();
        devices.dispatchPendingUpdates();
        return host;
    }

    static juce::String midiInput(DesktopController& controller)
    {
        for (const auto& device : controller.engine_->getDeviceManager().getMidiInDevices())
            if (te::HostedAudioDeviceInterface::isHostedMidiInputDevice(*device)) return device->getDeviceID();

        return {};
    }

    static void begin(DesktopController& controller, const project::Id& audio, const RecordingMidiInput& midi)
    {
        engine::AudioDeviceConfiguration configuration;
        configuration.type = "Hosted Device";
        configuration.input = "Hosted Device";
        configuration.output = "Hosted Device";
        controller.startPermittedInput(configuration, { audio }, true, false, midi);
    }

    static void disconnectMidi(DesktopController& controller, const juce::String& device)
    {
        auto& manager = controller.engine_->getDeviceManager();
        if (const auto input = manager.findMidiInputDeviceForID(device)) input->setEnabled(false);
        manager.dispatchPendingMidiUpdates();
    }
};

namespace {

void require(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

class MixedRecordingWorkflow final : public juce::Timer {
public:
    explicit MixedRecordingWorkflow(std::function<void(bool, juce::String)> done)
        : done_(std::move(done)),
          folder_(juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("ayotbi-mixed-" + juce::Uuid().toString())),
          controller_(std::make_unique<DesktopController>(folder_, folder_.getChildFile("catalogue.xml")))
    {
        controller_->addAudioTrack();
        controller_->addMidiTrack();
        const auto initial = controller_->snapshot();
        audio_ = initial.project->trackOrder.at(0);
        midi_ = initial.project->trackOrder.at(1);
        controller_->scanInstrument(plugins::bundledSine(), midi_);
        startTimerHz(40);
    }

    ~MixedRecordingWorkflow() override
    {
        stopTimer();
        stopping_.store(true);
        if (audioThread_.joinable()) audioThread_.join();

        controller_.reset();
        folder_.deleteRecursively();
    }

private:
    void audioLoop(te::HostedAudioDeviceInterface& host)
    {
        juce::AudioBuffer<float> block(2, 256);
        auto next = std::chrono::steady_clock::now();
        int played = 0;
        int frame = 0;
        while (!stopping_.load()) {
            block.clear();
            juce::FloatVectorOperations::fill(block.getWritePointer(0), 0.20f, block.getNumSamples());
            juce::MidiBuffer midi;
            const auto requested = inject_.load();
            if (requested != played) {
                if (frame == 0) midi.addEvent(juce::MidiMessage::noteOn(1, 64, static_cast<juce::uint8>(86)), 32);
                if (frame == 30) {
                    midi.addEvent(juce::MidiMessage::noteOff(1, 64), 128);
                    played = requested;
                    completedNotes_.store(played);
                    frame = -1;
                }
                ++frame;
            }
            host.processBlock(block, midi);
            next += std::chrono::microseconds(5333);
            std::this_thread::sleep_until(next);
        }
    }

    void begin(bool countIn)
    {
        controller_->setRecordingCountIn(countIn ? engine::RecordingCountIn::oneBar : engine::RecordingCountIn::off);
        MixedRecordingWorkflowAccess::begin(*controller_, audio_, { input_, midi_ });
        if (!controller_->recording() || !controller_->midiInputActive())
            throw std::runtime_error(std::string(countIn ? "First capture. " : "Capture after reopen. ") + controller_->status().toStdString());
    }

    void timerCallback() override
    {
        try {
            if (juce::Time::getMillisecondCounter() - started_ > 21000)
                throw std::runtime_error("Mixed recording exceeded the test deadline. " + controller_->status().toStdString());

            switch (stage_) {
            case Stage::scan: {
                if (controller_->busy()) return;

                before_ = controller_->snapshot().project;
                require(controller_->hasTrackInstrument(midi_, controller_->snapshot()), "Sine instrument did not attach");
                auto& host = MixedRecordingWorkflowAccess::host(*controller_);
                input_ = MixedRecordingWorkflowAccess::midiInput(*controller_);
                require(input_.isNotEmpty(), "Hosted MIDI input missing");
                begin(true);
                audioThread_ = std::thread([this, &host] { audioLoop(host); });
                stage_ = Stage::playing;
                return;
            }
            case Stage::playing:
                if (controller_->playing() && controller_->positionSeconds() < 0) sawCountIn_ = true;
                if (!controller_->playing() || controller_->positionSeconds() < 0.10) return;

                require(sawCountIn_, "Shared transport skipped the count-in");
                inject_.store(1);
                stage_ = Stage::stop;
                return;
            case Stage::stop:
                if (completedNotes_.load() != 1 || controller_->positionSeconds() < 0.45) return;

                controller_->stopInput();
                controller_->stopInput();
                stage_ = Stage::published;
                return;
            case Stage::published: {
                if (controller_->inputActive() || controller_->busy()) return;

                const auto snapshot = controller_->snapshot();
                const auto& project = *snapshot.project;
                if (project.audioClips.size() != 1 || project.midiClips.size() != 1) {
                    std::string count = "Audio " + std::to_string(project.audioClips.size()) + ", MIDI "
                        + std::to_string(project.midiClips.size());
                    for (const auto& backup : folder_.getChildFile(".local/midi").findChildFiles(juce::File::findFiles, false, "*.mid")) {
                        auto input = backup.createInputStream();
                        juce::MidiFile notes;
                        if (input && notes.readFrom(*input) && notes.getNumTracks() > 0)
                            count += ", raw MIDI events " + std::to_string(notes.getTrack(0)->getNumEvents());
                    }
                    throw std::runtime_error("Two inputs did not publish together. " + count + ". " + controller_->status().toStdString());
                }

                const auto& audio = project.audioClips.begin()->second;
                const auto& midi = project.midiClips.begin()->second;
                require(audio.trackId == audio_ && midi.trackId == midi_, "Inputs were recorded on the wrong tracks");
                const auto& notes = project.patterns.at(midi.patternId).notes;
                require(notes.size() == 1 && notes.begin()->second.pitch == 64 && notes.begin()->second.velocity == 86,
                    "Recorded note pitch or velocity differs");
                const auto note = project::Ticks { midi.position.value + notes.begin()->second.position.value };
                const auto noteTime = project::secondsAtTicks(project, note);
                require(noteTime > 0.06 && noteTime < 0.24, "Shared transport placed the note outside the recorded playback time");
                require(audio.sourceLength.value > 18000 && audio.sourceLength.value < 42000,
                    "Audio take duration includes count-in or ends before the note");

                juce::WavAudioFormat wav;
                std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(controller_->audioFile(audio.assetHash).createInputStream().release(), true));
                require(reader != nullptr, "Recorded WAV asset is unreadable");
                juce::AudioBuffer<float> file(1, 1024);
                require(reader->read(&file, 0, 1024, audio.sourceOffset.value + 2000, true, false)
                    && file.getMagnitude(0, 1024) > 0.18f, "Hosted audio did not reach the recorded WAV");

                require(controller_->execute(project::Undo {}) && *controller_->snapshot().project == *before_,
                    "Undo did not restore both tracks in one operation");
                require(controller_->execute(project::Redo {}), "Redo did not restore the mixed capture");
                controller_->save();
                stage_ = Stage::save;
                return;
            }
            case Stage::save:
                if (controller_->busy()) return;

                require(!controller_->dirty(), "Mixed recording did not save");
                controller_->open(folder_);
                stage_ = Stage::reopen;
                return;
            case Stage::reopen: {
                if (controller_->busy()) return;

                const auto current = controller_->snapshot();
                require(current.project->audioClips.size() == 1 && current.project->midiClips.size() == 1,
                    "Reopening lost one of the mixed inputs");
                before_ = current.project;
                const auto recordings = folder_.getChildFile(".local/recordings");
                rawWavCount_ = recordings.findChildFiles(juce::File::findFiles, true, "*.wav").size();
                controller_->seek(1.0);
                begin(false);
                stage_ = Stage::injectFault;
                return;
            }
            case Stage::injectFault:
                if (!controller_->playing() || controller_->positionSeconds() < 1.1) return;

                inject_.store(2);
                stage_ = Stage::disconnect;
                return;
            case Stage::disconnect:
                if (completedNotes_.load() != 2 || controller_->positionSeconds() < 1.45) return;

                MixedRecordingWorkflowAccess::disconnectMidi(*controller_, input_);
                stage_ = Stage::verifyFault;
                return;
            case Stage::verifyFault: {
                if (controller_->inputActive() || controller_->busy()) return;

                require(*controller_->snapshot().project == *before_, "A disconnected input left an incomplete project edit");
                const auto recordings = folder_.getChildFile(".local/recordings");
                require(recordings.findChildFiles(juce::File::findFiles, true, "*.wav").size() > rawWavCount_,
                    "The audio source was lost after MIDI disconnect");
                require(folder_.getChildFile(".local/midi").findChildFiles(juce::File::findFiles, false, "*.mid").size() >= 2,
                    "The MIDI sources were not preserved");
                require(controller_->setPlaybackLoop({}, { 3840 }), "Could not set the shared recording loop");
                begin(false);
                stage_ = Stage::loopFirst;
                return;
            }
            case Stage::loopFirst:
                if (!controller_->playing() || controller_->positionSeconds() < 0.10) return;

                inject_.store(3);
                stage_ = Stage::loopSecond;
                return;
            case Stage::loopSecond:
                if (controller_->positionSeconds() > 1.75) reachedLoopEnd_ = true;
                if (!reachedLoopEnd_ || completedNotes_.load() != 3 || controller_->positionSeconds() > 0.30) return;

                inject_.store(4);
                stage_ = Stage::loopStop;
                return;
            case Stage::loopStop:
                if (completedNotes_.load() != 4 || controller_->positionSeconds() < 0.50) return;

                controller_->stopInput();
                stage_ = Stage::loopPublished;
                return;
            case Stage::loopPublished: {
                if (controller_->inputActive() || controller_->busy()) return;

                const auto current = controller_->snapshot();
                const auto& takes = current.project->takeGroups;
                const auto audio = std::ranges::find_if(takes, [&](const auto& item) { return item.second.trackId == audio_; });
                const auto midi = std::ranges::find_if(takes, [&](const auto& item) { return item.second.trackId == midi_; });
                if (audio == takes.end() || midi == takes.end())
                    throw std::runtime_error("Mixed loop did not produce a take group on each track. " + controller_->status().toStdString());

                require(audio->second.audioTakes.size() == 2 && midi->second.midiTakes.size() == 2,
                    "Mixed loop dropped the full or partial pass");
                require(controller_->execute(project::Undo {}) && *controller_->snapshot().project == *before_,
                    "Mixed loop did not undo both take groups together");
                require(controller_->setPlaybackLoop(punch_.begin, punch_.end), "Could not set the shared punch range");
                controller_->togglePlaybackLoop();
                controller_->togglePunchRecording();
                controller_->seek(0.07);
                begin(false);
                stage_ = Stage::punchInput;
                return;
            }
            case Stage::punchInput:
                if (!controller_->playing() || controller_->positionSeconds() < 0.16) return;

                inject_.store(5);
                stage_ = Stage::punchPublished;
                return;
            case Stage::punchPublished: {
                if (controller_->inputActive() || controller_->busy()) return;

                require(completedNotes_.load() == 5, "Punch stopped before the recorded note ended");
                const auto current = controller_->snapshot();
                const auto& project = *current.project;
                const auto capturedInRange = [&](const auto& clips, const auto& originals) {
                    return std::ranges::any_of(clips, [&](const auto& item) {
                        const auto range = project::clipTickRange(project, item.second);
                        return !originals.contains(item.first) && range && range->begin == punch_.begin && range->end <= punch_.end;
                    });
                };
                require(capturedInRange(project.audioClips, before_->audioClips) && capturedInRange(project.midiClips, before_->midiClips),
                    "Shared punch did not stop and publish both inputs in range");
                require(project.audioClips.contains(before_->audioClips.begin()->first) && project.midiClips.contains(before_->midiClips.begin()->first),
                    "Shared punch removed the original material before the punch");
                require(controller_->execute(project::Undo {}) && *controller_->snapshot().project == *before_,
                    "Shared punch did not undo both input edits together");
                finish(true, "Shared count-in, linear, loop and punch recording, Undo, reopen and disconnect recovery passed");
                return;
            }
            }
        } catch (const std::exception& failure) {
            finish(false, juce::String::fromUTF8(failure.what()));
        }
    }

    void finish(bool ok, juce::String result)
    {
        stopTimer();
        auto done = std::move(done_);
        done(ok, std::move(result));
    }

    enum class Stage {
        scan, playing, stop, published, save, reopen, injectFault, disconnect, verifyFault,
        loopFirst, loopSecond, loopStop, loopPublished, punchInput, punchPublished
    };
    Stage stage_ = Stage::scan;
    std::function<void(bool, juce::String)> done_;
    juce::File folder_;
    std::unique_ptr<DesktopController> controller_;
    project::Id audio_, midi_;
    juce::String input_;
    std::shared_ptr<const project::Project> before_;
    std::thread audioThread_;
    std::atomic_bool stopping_ { false };
    std::atomic_int inject_ { 0 }, completedNotes_ { 0 };
    bool sawCountIn_ = false;
    bool reachedLoopEnd_ = false;
    const project::PunchRange punch_ { { 288 }, { 768 } };
    int rawWavCount_ = 0;
    const juce::uint32 started_ = juce::Time::getMillisecondCounter();
};

}

std::unique_ptr<juce::Timer> startMixedRecordingWorkflow(std::function<void(bool, juce::String)> done)
{
    return std::make_unique<MixedRecordingWorkflow>(std::move(done));
}

}
