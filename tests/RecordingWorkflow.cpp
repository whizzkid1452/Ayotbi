#include "RecordingWorkflow.h"
#include "desktop/AudioImport.h"
#include "engine/AudioRecording.h"
#include "project/PunchEdit.h"

#include <chrono>
#include <thread>
#include <cmath>
#include <cstring>

namespace ayotbi::desktop::testing {
namespace {
namespace te = tracktion::engine;

void require(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
template <typename T> T stored(storage::StoreResult<T> result)
{
    if (const auto* error = std::get_if<storage::StoreError>(&result)) throw std::runtime_error(error->message);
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
    explicit Properties(juce::File folder) : PropertyStorage("AyotbiRecordingTest"), folder_(std::move(folder)) {}
    juce::File getAppCacheFolder() override { return folder_; }
    juce::File getAppPrefsFolder() override { return folder_; }
private:
    juce::File folder_;
};

class RecordingWorkflow final : public juce::Timer {
public:
    RecordingWorkflow(std::function<void(bool, juce::String)> completion, bool withCountIn)
        : completion_(std::move(completion)), withCountIn_(withCountIn)
    {
        try { prepare(); startTimerHz(50); }
        catch (const std::exception& error) { juce::MessageManager::callAsync([this, message = juce::String::fromUTF8(error.what())] { completion_(false, message); }); }
    }
    ~RecordingWorkflow() override
    {
        stopTimer();
        if (recorder_) { recorder_->onFinished = {}; recorder_->detach(); }
        stopping_.store(true); if (audio_.joinable()) audio_.join();
        recorder_.reset(); runtime_.reset(); engine_.reset();
        folder_.deleteRecursively();
    }

private:
    void prepare()
    {
        require(folder_.createDirectory().wasOk(), "Cannot create recording fixture");
        engine_ = std::make_unique<te::Engine>(std::make_unique<Properties>(folder_.getChildFile("engine")), nullptr, std::make_unique<Behaviour>());
        engine_->getPropertyStorage().setProperty(te::SettingID::hasEnabledMidiDefaultDevs, true);
        auto& hosted = engine_->getDeviceManager().getHostedAudioDeviceInterface();
        te::HostedAudioDeviceInterface::Parameters parameters;
        parameters.sampleRate = 48000; parameters.blockSize = 256; parameters.inputChannels = 2; parameters.outputChannels = 2;
        parameters.inputLatencyNumSamples = 128; parameters.outputLatencyNumSamples = 256;
        hosted.initialise(parameters); hosted.prepareToPlay(48000, 256);
        require(engine_->getDeviceManager().deviceManager.getCurrentAudioDeviceType() == "Hosted Device", "Test opened a physical audio driver");

        const auto source = folder_.getChildFile("reference.wav");
        juce::WavAudioFormat wav;
        auto output = source.createOutputStream(); require(output != nullptr, "Cannot create pulse source");
        std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(output.release(), 48000, 2, 24, {}, 0));
        require(writer != nullptr, "Cannot create pulse writer");
        juce::AudioBuffer<float> pulse(2, 96000); pulse.clear();
        for (int channel = 0; channel < 2; ++channel) for (int sample = 24000; sample < 24008; ++sample) pulse.setSample(channel, sample, 0.5f);
        require(writer->writeFromAudioSampleBuffer(pulse, 0, pulse.getNumSamples()), "Cannot write pulse"); writer.reset();
        storage::ProjectStore store(folder_.getChildFile("song").getFullPathName().toStdString());
        const auto hash = stored(store.importContent(storage::ContentKind::audio, source.getFullPathName().toStdString()));
        project::Project project; project.id = "recording-test"; project.name = "Recording";
        if (withCountIn_) {
            project.timeSignatures.front().numerator = 5;
            project.timeSignatures.push_back({ "new-meter", { 4800 }, 7, 8 });
        }

        project::Track reference; reference.name = "Reference";
        project::Track destination; destination.name = "Recorded";
        project.tracks.emplace("reference", reference); project.tracks.emplace("recorded", destination);
        project.trackOrder = { "reference", "recorded" };
        project::Route referenceRoute; referenceRoute.sourceTrackId = "reference";
        project::Route recordRoute; recordRoute.sourceTrackId = "recorded";
        project.routes.emplace("reference-out", referenceRoute); project.routes.emplace("recorded-out", recordRoute);
        project.assets.emplace(hash, project::AudioAsset { 48000, 2, { 96000 } });
        project::AudioClip pulseClip; pulseClip.trackId = "reference"; pulseClip.assetHash = hash; pulseClip.sourceLength.value = 96000;
        project.audioClips.emplace("pulse", pulseClip);
        model_ = project;
        project::Editor editor(project, "recording-generation");
        runtime_ = std::make_unique<engine::TracktionProjectRuntime>(*engine_, editor.snapshot(), store, engine::PluginRegistry {});
        recorder_ = std::make_unique<engine::AudioRecording>(*engine_, diagnostics_);
        recorder_->onFinished = [this](engine::AudioRecordingResult result) { result_ = std::move(result); };

        engine::AudioDeviceConfiguration configuration;
        configuration.type = "Hosted Device"; configuration.input = "Hosted"; configuration.output = "Hosted"; configuration.channels = 2;
        // The software cable feeds the previous output block back into input.
        // Device input/output latency is automatic; compensate only this extra block.
        configuration.manualAdjustmentMs = 256.0 / 48000 * 1000;
        configuration_ = configuration;
        require(engine::validateAudioDeviceConfiguration(configuration).wasOk(), "Valid recording setup was rejected");
        auto invalid = configuration; invalid.input = {};
        require(engine::validateAudioDeviceConfiguration(invalid).failed(), "Missing input was accepted");
        invalid = configuration; invalid.manualAdjustmentMs = 501;
        require(engine::validateAudioDeviceConfiguration(invalid).failed(), "Out-of-range loopback adjustment was accepted");
        require(recorder_->start(runtime_->edit(), "missing", folder_.getChildFile("takes"), configuration, true, false).failed(), "Missing record track was accepted");

        audio_ = std::thread([&hosted, this] {
            juce::AudioBuffer<float> block(2, 256), feedback(2, 256); feedback.clear();
            juce::MidiBuffer midi;
            auto next = std::chrono::steady_clock::now();
            while (!stopping_.load()) {
                for (int channel = 0; channel < 2; ++channel) block.copyFrom(channel, 0, feedback, channel, 0, 256);
                if (monitorInput_.load()) for (int channel = 0; channel < 2; ++channel) juce::FloatVectorOperations::fill(block.getWritePointer(channel), 0.125f, 256);
                if (multitrackInput_.load()) {
                    juce::FloatVectorOperations::fill(block.getWritePointer(0), 0.2f, 256);
                    juce::FloatVectorOperations::fill(block.getWritePointer(1), -0.35f, 256);
                }
                hosted.processBlock(block, midi);
                outputPeak_.store(std::max(outputPeak_.load(), block.getMagnitude(0, block.getNumSamples())));
                for (int channel = 0; channel < 2; ++channel) feedback.copyFrom(channel, 0, block, channel, 0, 256);
                blocks_.fetch_add(1);
                next += std::chrono::microseconds(5333); std::this_thread::sleep_until(next);
            }
        });
        const auto started = recorder_->start(runtime_->edit(), "recorded", folder_.getChildFile("takes"),
            configuration, true, false, withCountIn_ ? engine::RecordingCountIn::oneBar : engine::RecordingCountIn::off);
        if (started.failed()) throw std::runtime_error(started.getErrorMessage().toStdString());
    }

    void timerCallback() override
    {
        try {
            require(juce::Time::getMillisecondCounter() - started_ < 20000, "Recording workflow exceeded 20 seconds");
            if (phase_ == 1) {
                if (!faultInjected_ && blocks_.load() - phaseStartBlock_ >= 100) {
                    faultInjected_ = true; juce::Logger::writeToLog("*** ERROR: Audio recording can't keep up!");
                }
                if (!result_) return;
                require(result_->fault == engine::RecordingFault::writeBacklog && result_->takes.size() == 1
                    && result_->takes.front().file.existsAsFile(), "Queue failure did not stop and retain the partial take");
                recorder_->detach(); result_.reset(); phase_ = 2; phaseStartBlock_ = blocks_.load();
                monitorInput_.store(true); outputPeak_.store(0);
                runtime_->edit().getTransport().setPosition(tracktion::TimePosition::fromSeconds(0));
                require(recorder_->start(runtime_->edit(), "recorded", folder_.getChildFile("monitor"), configuration_, false, true).wasOk(), "Monitor start failed");
                return;
            }
            if (phase_ == 2) {
                if (!monitorStopped_ && blocks_.load() - phaseStartBlock_ >= 40) {
                    require(outputPeak_.load() > 0.05f, "Live input monitoring did not reach the engine output");
                    monitorStopped_ = true; recorder_->stop();
                }
                if (!result_) return;
                require(result_->takes.empty(), "Monitoring created an unrequested recording");
                recorder_->detach();
                result_.reset();
                phase_ = 3;
                runtime_->edit().getTransport().setPosition(tracktion::TimePosition::fromSeconds(0));
                require(recorder_->start(runtime_->edit(), "recorded", folder_.getChildFile("punch"), configuration_,
                    true, false, engine::RecordingCountIn::off, 0.75).wasOk(), "Hosted audio punch did not start");
                return;
            }
            if (phase_ == 3) {
                if (!result_) return;
                require(result_->fault == engine::RecordingFault::none && result_->takes.size() == 1, "Audio punch did not auto-stop with one take");
                const auto take = result_->takes.front();
                recorder_->detach();
                verifyPunch(take);
                if (withCountIn_) {
                    result_.reset();
                    phase_ = 4;
                    runtime_->edit().getTransport().setPosition(tracktion::TimePosition::fromSeconds(4.25));
                    require(recorder_->start(runtime_->edit(), "recorded", folder_.getChildFile("mixed-meter"), configuration_,
                        true, false, engine::RecordingCountIn::oneBar, 4.75).wasOk(), "Mixed-meter recording did not start");
                    return;
                }

                monitorInput_.store(false);
                multitrackInput_.store(true);
                phase_ = 5;
                beginMultitrack("multitrack");
                return;
            }
            if (phase_ == 5 || phase_ == 6) {
                if (!multiStopped_ && blocks_.load() - phaseStartBlock_ >= 110) {
                    multiStopped_ = true;
                    if (phase_ == 5) recorder_->stop();
                    else juce::Logger::writeToLog("*** ERROR: Audio recording can't keep up!");
                }
                if (!result_) return;

                const auto expected = phase_ == 5 ? engine::RecordingFault::none : engine::RecordingFault::writeBacklog;
                require(result_->fault == expected && result_->takes.size() == 2, "The two inputs did not finalize together");
                verifyMultitrack(result_->takes);
                recorder_->detach();
                if (phase_ == 5) {
                    phase_ = 6;
                    beginMultitrack("multitrack-fault");
                    return;
                }

                phase_ = 7;
                result_.reset();
                multiStopped_ = false;
                phaseStartBlock_ = blocks_.load();
                const tracktion::TimeRange cycle { tracktion::TimePosition::fromSeconds(3.0), tracktion::TimePosition::fromSeconds(5.0) };
                const auto started = recorder_->start(runtime_->edit(), std::vector<project::Id> { "reference", "recorded" },
                    folder_.getChildFile("cycle"), configuration_, true, false, engine::RecordingCountIn::off, {}, cycle);
                if (started.failed()) throw std::runtime_error(started.getErrorMessage().toStdString());
                return;
            }
            if (phase_ == 7) {
                if (!multiStopped_ && blocks_.load() - phaseStartBlock_ >= 950) {
                    multiStopped_ = true;
                    recorder_->stop();
                }
                if (!result_) return;

                if (result_->fault != engine::RecordingFault::none || result_->takes.size() != 2)
                    throw std::runtime_error("Cycle capture failed: " + result_->warning.toStdString());
                recorder_->detach();
                verifyCycleCapture(result_->takes);
                stopTimer();
                completion_(true, "Hosted recording, two independent inputs, interrupted raw takes, cycle passes, multitrack punch and Undo passed");
                return;
            }
            const auto& transport = runtime_->edit().getTransport();
            if (phase_ == 4) {
                if (transport.isRecording()) {
                    const auto click = runtime_->edit().getClickTrackRange();
                    require(std::abs(click.getStart().inSeconds() - 2.5) < 0.000001
                        && std::abs(click.getEnd().inSeconds() - 4.125) < 0.000001,
                        "The count-in did not span the preceding 7/8 bar");
                    checkedMixedCountIn_ = true;
                }
                if (!result_) return;

                require(checkedMixedCountIn_ && result_->fault == engine::RecordingFault::none && result_->takes.size() == 1
                    && result_->takes.front().startSeconds >= 4.25, "The mixed-meter count-in leaked into the recorded take");
                stopTimer();
                completion_(true, "Hosted recording and exact count-in at the 5/4 to 7/8 transition passed");
                return;
            }

            if (transport.isPlaying() && transport.getPosition().inSeconds() < 0.0 && outputPeak_.load() > 0.01f)
                heardCountIn_ = true;
            const int stopAfterBlocks = withCountIn_ ? 960 : 480;
            if (!stopRequested_ && blocks_.load() >= stopAfterBlocks) { stopRequested_ = true; recorder_->stop(); }
            if (!result_) return;
            if (result_->fault != engine::RecordingFault::none || result_->takes.size() != 1)
                throw std::runtime_error("Hosted recording failed: fault=" + std::to_string(static_cast<int>(result_->fault))
                    + " takes=" + std::to_string(result_->takes.size()) + " warning=" + result_->warning.toStdString());
            require(heardCountIn_ == withCountIn_ && runtime_->edit().getNumCountInBeats() == (withCountIn_ ? 5 : 0),
                "Audio recording did not apply the selected count-in");
            const auto take = result_->takes.front();
            require(take.startSeconds >= 0.0, "Audio recording published the count-in as a clip");
            recorder_->detach();
            require(!recorder_->active(), "Input did not detach");
            juce::AudioFormatManager formats; formats.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(take.file));
            require(reader && reader->lengthInSamples > 24000 && std::abs(reader->sampleRate - 48000) < 0.01, "Recorded WAV is incomplete");
            juce::AudioBuffer<float> recorded(2, static_cast<int>(reader->lengthInSamples));
            require(reader->read(&recorded, 0, recorded.getNumSamples(), 0, true, true), "Cannot decode recorded take");
            int peak = 0;
            for (int sample = 1; sample < recorded.getNumSamples(); ++sample)
                if (std::abs(recorded.getSample(0, sample)) > std::abs(recorded.getSample(0, peak))) peak = sample;
            require(recorded.getMagnitude(0, recorded.getNumSamples()) > 0.1f, "Software loopback recorded silence");
            const auto timelineSample = static_cast<long long>(std::llround((take.startSeconds - take.offsetSeconds) * 48000)) + peak;
            require(std::abs(timelineSample - 24000) <= 1, ("Loopback alignment differs: expected 24000, observed " + std::to_string(timelineSample)).c_str());
            verifyPublication(take);
            verifyRecovery(take.file, formats);
            juce::Logger::writeToLog("*** ERROR: Audio recording can't keep up!");
            require(diagnostics_.fault() == engine::RecordingFault::writeBacklog, "Engine queue overflow was not translated");
            diagnostics_.clear(); juce::Logger::writeToLog("*** ERROR: Audio recording failed to write to disk!");
            require(diagnostics_.fault() == engine::RecordingFault::diskWrite, "Engine disk error was not translated");
            result_.reset(); phase_ = 1; phaseStartBlock_ = blocks_.load();
            runtime_->edit().getTransport().setPosition(tracktion::TimePosition::fromSeconds(0));
            require(recorder_->start(runtime_->edit(), "recorded", folder_.getChildFile("fault-takes"), configuration_, true, false).wasOk(), "Fault-path recording start failed");
        } catch (const std::exception& error) { stopTimer(); completion_(false, juce::String::fromUTF8(error.what())); }
    }

    void beginMultitrack(const juce::String& directory)
    {
        result_.reset();
        multiStopped_ = false;
        phaseStartBlock_ = blocks_.load();
        runtime_->edit().getTransport().setPosition(tracktion::TimePosition::fromSeconds(3.0));
        const auto target = folder_.getChildFile(directory);
        const auto started = recorder_->start(runtime_->edit(), std::vector<project::Id> { "reference", "recorded" },
            target, configuration_, true, false);
        if (started.failed()) throw std::runtime_error(started.getErrorMessage().toStdString());
    }

    void verifyMultitrack(const std::vector<engine::RecordedAudioTake>& takes)
    {
        require(takes[0].file != takes[1].file && std::abs(takes[0].startSeconds - takes[1].startSeconds) < 0.00001
            && std::abs(takes[0].lengthSeconds - takes[1].lengthSeconds) < 0.0001, "Multitrack recordings did not share a capture window");
        juce::WavAudioFormat wav;
        for (const auto& take : takes) {
            auto stream = take.file.createInputStream();
            require(stream != nullptr, "A multitrack WAV was not preserved");
            std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(stream.release(), true));
            require(reader && reader->numChannels == 1 && reader->lengthInSamples > 4096, "A physical channel was not recorded in mono");
            juce::AudioBuffer<float> signal(1, 256);
            require(reader->read(&signal, 0, signal.getNumSamples(), 1024, true, false), "Cannot decode a multitrack WAV");
            const auto expected = take.trackId == "reference" ? 0.2f : -0.35f;
            require(std::abs(signal.getSample(0, 128) - expected) < 0.02f, "A hardware channel was recorded on the wrong track");
        }

        const auto projectFolder = folder_.getChildFile("multitrack-publication");
        storage::ProjectStore store(projectFolder.getFullPathName().toStdString());
        (void)stored(store.importContent(storage::ContentKind::audio, folder_.getChildFile("reference.wav").getFullPathName().toStdString()));
        project::Editor editor(model_, "multitrack-publication");
        const auto commands = stored(importRecordingTakes(takes, editor.snapshot(), folder_.getChildFile("scratch"), store)).edit;
        require(editor.execute({ "publish-all", "multitrack-publication", 0, commands }).accepted
            && editor.snapshot().project->audioClips.size() == 3, "Both takes did not enter one edit");
        (void)stored(store.save(editor.snapshot(), phase_ == 6 ? std::optional(stored(store.load()).documentHash) : std::nullopt));
        require(stored(store.load()).project == *editor.snapshot().project, "Saved recording lost one of the input tracks");
        require(editor.execute({ "undo-all", "multitrack-publication", 1, project::Undo {} }).accepted
            && *editor.snapshot().project == model_, "One Undo did not restore the multitrack arrangement");
    }

    void verifyCycleCapture(const std::vector<engine::RecordedAudioTake>& takes)
    {
        const auto projectFolder = folder_.getChildFile("cycle-publication");
        storage::ProjectStore store(projectFolder.getFullPathName().toStdString());
        (void)stored(store.importContent(storage::ContentKind::audio, folder_.getChildFile("reference.wav").getFullPathName().toStdString()));
        auto original = model_;
        original.schemaVersion = project::clipLoopProjectSchema;
        for (const auto& track : original.trackOrder) {
            auto old = original.audioClips.at("pulse");
            old.trackId = track;
            old.position = { 4800 };
            old.loop = project::ClipLoop<project::Samples> { {}, { 192000 } };
            original.audioClips.emplace(track + "-old", std::move(old));
        }
        project::Editor editor(original, "cycle-publication");
        const project::PunchRange range { { 5760 }, { 9600 } };
        const AudioCaptureOptions options { range, CycleCapture { range, "capture-session" } };
        std::vector<juce::int64> rawSizes;
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        for (const auto& take : takes) {
            std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(take.file));
            require(reader && reader->lengthInSamples > 192000, "The engine shortened the continuous source to one pass");
            rawSizes.push_back(take.file.getSize());
        }

        const auto imported = stored(importRecordingTakes(takes, editor.snapshot(), folder_.getChildFile("scratch"), store, {}, options));
        require(imported.selections.size() == takes.size(), "Cycle recording did not identify the captured tracks");
        const auto& commands = imported.edit;
        require(editor.execute({ "publish-cycle", "cycle-publication", 0, commands }).accepted, "Could not commit cycle recording");
        const auto captured = editor.snapshot();
        require(captured.project->schemaVersion == project::cycleTakeProjectSchema && captured.project->takeGroups.size() == 2,
            "The capture did not create a take group for each input");
        for (const auto& selection : imported.selections) {
            require(selection.group.has_value(), "Capture did not identify its new take group");
            const auto& group = captured.project->takeGroups.at(*selection.group);
            require(group.trackId == selection.track && group.sections.front().takeId == selection.take
                && group.audioTakes.contains(selection.take), "Take selection did not match the comp that will play");
        }
        for (const auto& [id, group] : captured.project->takeGroups) {
            (void)id;
            require(group.captureGroup == "capture-session" && group.takeOrder.size() >= 3 && group.sections.size() == 1
                && group.sections.front().takeId == group.takeOrder[1], "Cycle did not keep the complete second pass selected");
            for (std::size_t index = 0; index < group.takeOrder.size(); ++index) {
                const auto& clip = group.audioTakes.at(group.takeOrder[index]);
                require(clip.sourceOffset.value == static_cast<std::int64_t>(index * 96000) && clip.position == range.begin,
                    "Cycle take boundaries do not match the sample windows of the full recording");
            }
            const auto& before = captured.project->audioClips.at(group.trackId + "-old");
            require(before.position.value == 4800 && before.playbackLength().value == 24000,
                "Punch replaced material before the loop boundary");
            const auto tail = std::ranges::find_if(captured.project->audioClips, [&trackId = group.trackId, &range](const auto& entry) {
                return entry.second.trackId == trackId && entry.second.position == range.end;
            });
            require(tail != captured.project->audioClips.end(), "Punch discarded material after the loop boundary");
        }
        for (std::size_t index = 0; index < takes.size(); ++index)
            require(takes[index].file.getSize() == rawSizes[index], "Publishing takes modified the continuous input WAV");

        (void)stored(store.save(captured, {}));
        require(stored(store.load()).project == *captured.project, "Reopening lost capture group identity or take order");
        require(editor.execute({ "undo-cycle", "cycle-publication", 1, project::Undo {} }).accepted
            && *editor.snapshot().project == original, "One Undo did not restore both punched tracks");
    }

    void verifyPunch(const engine::RecordedAudioTake& take)
    {
        auto original = model_;
        auto prior = original.audioClips.at("pulse");
        prior.trackId = "recorded";
        original.audioClips.emplace("previous", prior);
        project::Editor editor(original, "audio-punch");
        storage::ProjectStore store(folder_.getChildFile("song").getFullPathName().toStdString());
        auto capture = stored(importRecordingTakes({ take }, editor.snapshot(), folder_.getChildFile("scratch"), store)).edit;
        auto plan = project::planPunchRecording(original, "recorded", { { 480 }, { 1440 } }, std::move(capture), [] { return "previous-tail"; });
        require(std::holds_alternative<project::Apply>(plan)
            && editor.execute({ "apply-punch", "audio-punch", 0, std::get<project::Apply>(std::move(plan)) }).accepted,
            "Hosted audio punch could not be applied");
        const auto& clips = editor.snapshot().project->audioClips;
        require(clips.size() == 4 && clips.at("pulse") == original.audioClips.at("pulse")
            && clips.at("previous").sourceLength.value == 12000
            && clips.at("previous-tail").position.value == 1440
            && clips.at("previous-tail").sourceOffset.value == 36000, "Audio punch changed content outside its range");

        const auto recorded = std::find_if(clips.begin(), clips.end(), [](const auto& entry) {
            return entry.second.position.value == 480 && entry.second.trackId == "recorded";
        });
        require(recorded != clips.end() && recorded->second.sourceLength.value == 24000
            && std::abs(recorded->second.sourceOffset.value - 12000) <= 1 && take.file.existsAsFile(),
            "Recorded audio was not clipped to the exact punch sample boundaries");
        require(editor.execute({ "undo-punch", "audio-punch", 1, project::Undo {} }).accepted
            && *editor.snapshot().project == original, "Audio punch Undo did not restore the prior arrangement");
    }

    void verifyRecovery(const juce::File& file, juce::AudioFormatManager& formats)
    {
        juce::MemoryBlock bytes; require(file.loadFileAsData(bytes), "Cannot read recovery fixture");
        auto* data = static_cast<unsigned char*>(bytes.getData());
        std::size_t position = 12;
        while (position + 8 <= bytes.getSize()) {
            const auto size = juce::ByteOrder::littleEndianInt(data + position + 4);
            if (std::memcmp(data + position, "data", 4) == 0) { std::memset(data + position + 4, 0, 4); break; }
            position += 8 + size + (size % 2);
        }
        require(position + 8 < bytes.getSize(), "Recovery fixture has no data chunk");
        const auto partial = folder_.getChildFile("interrupted.wav");
        require(partial.replaceWithData(bytes.getData(), bytes.getSize() - 1), "Cannot create partial final frame");
        juce::MemoryBlock original; require(partial.loadFileAsData(original), "Cannot read partial fixture");
        storage::ProjectStore store(folder_.getChildFile("recovered").getFullPathName().toStdString());
        const auto recovered = stored(recoverAudioRecording(partial, folder_.getChildFile("scratch"), store));
        require(recovered.asset.length.value == static_cast<juce::int64>((original.getSize() - position - 8) / 6)
            && recovered.asset.channels == 2, "Recovery did not retain exactly the complete PCM frames");
        juce::MemoryBlock preserved; require(partial.loadFileAsData(preserved) && preserved == original, "Recovery modified the original interrupted file");
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(juce::File(store.contentPath(storage::ContentKind::audio, recovered.hash).string())));
        require(reader && reader->lengthInSamples == recovered.asset.length.value, "Recovered asset header is invalid");
        const auto unsupported = folder_.getChildFile("invalid.wav"); unsupported.replaceWithText("not a wave");
        require(std::holds_alternative<storage::StoreError>(recoverAudioRecording(unsupported, folder_.getChildFile("scratch"), store)), "Invalid recovery data was accepted");
    }

    void verifyPublication(const engine::RecordedAudioTake& take)
    {
        project::Editor editor(model_, "publication");
        storage::ProjectStore store(folder_.getChildFile("song").getFullPathName().toStdString());
        auto recording = stored(importRecordingTakes({ take }, editor.snapshot(), folder_.getChildFile("scratch"), store));
        require(editor.execute({ "publish", "publication", 0, std::move(recording.edit) }).accepted, "Completed take did not enter the model");
        require(recording.selections.size() == 1, "Single recording did not identify its new clip");
        const auto& selection = recording.selections.front();
        require(!selection.group && selection.track == take.trackId && !model_.audioClips.contains(selection.take)
            && editor.snapshot().project->audioClips.at(selection.take).trackId == selection.track,
            "Single recording selected another track, a previous clip or a take group");
        require(editor.snapshot().project->audioClips.size() == 2 && editor.snapshot().project->assets.size() == 2, "Completed take did not register a clip and asset together");
        require(editor.execute({ "undo", "publication", 1, project::Undo {} }).accepted && *editor.snapshot().project == model_, "One Undo did not restore the project before recording");
        auto invalid = take; invalid.trackId = "absent";
        require(std::holds_alternative<storage::StoreError>(importRecordingTakes({ invalid }, editor.snapshot(), folder_.getChildFile("scratch"), store)), "Missing recording target was accepted");
        invalid = take; invalid.lengthSeconds = std::numeric_limits<double>::infinity();
        require(std::holds_alternative<storage::StoreError>(importRecordingTakes({ invalid }, editor.snapshot(), folder_.getChildFile("scratch"), store)), "Invalid recording duration was accepted");
    }

    std::function<void(bool, juce::String)> completion_;
    const bool withCountIn_;
    juce::File folder_ = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("ayotbi-recording-" + juce::Uuid().toString());
    engine::RecordingDiagnostics diagnostics_;
    std::unique_ptr<te::Engine> engine_;
    std::unique_ptr<engine::TracktionProjectRuntime> runtime_;
    std::unique_ptr<engine::AudioRecording> recorder_;
    project::Project model_;
    engine::AudioDeviceConfiguration configuration_;
    std::optional<engine::AudioRecordingResult> result_;
    std::thread audio_;
    std::atomic_bool stopping_ { false };
    std::atomic<int> blocks_ { 0 };
    std::atomic_bool monitorInput_ { false };
    std::atomic_bool multitrackInput_ { false };
    std::atomic<float> outputPeak_ { 0 };
    bool stopRequested_ = false, heardCountIn_ = false, checkedMixedCountIn_ = false;
    int phase_ = 0, phaseStartBlock_ = 0;
    bool faultInjected_ = false, monitorStopped_ = false, multiStopped_ = false;
    juce::uint32 started_ = juce::Time::getMillisecondCounter();
};
}

std::unique_ptr<juce::Timer> startRecordingWorkflow(std::function<void(bool, juce::String)> completion, bool withCountIn)
{
    return std::make_unique<RecordingWorkflow>(std::move(completion), withCountIn);
}
}
