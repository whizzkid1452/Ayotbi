#include "RenderWorkflow.h"
#include "desktop/DesktopController.h"
#include "desktop/SamplePreview.h"
#include "desktop/RenderPanel.h"
#include "desktop/Workspace.h"
#include "engine/ProjectEngineBehaviour.h"
#include "engine/DeviceUpdates.h"
#include "project/SongForm.h"
#include "render/RenderJob.h"
#include "plugin_probe/ChildRunner.h"
#include "plugin_probe/ProbeParameter.h"
#include "storage/FileIO.h"
#include "storage/JuceFilePath.h"

#include <juce_cryptography/juce_cryptography.h>

#include <chrono>
#include <cmath>
#include <numbers>
#include <thread>

namespace ayotbi::desktop::testing {
namespace {
namespace te = tracktion::engine;
int checks = 0;
void require(bool value, const std::string& message) { ++checks; if (!value) throw std::runtime_error(message); }
template <typename T> T stored(storage::StoreResult<T> value)
{
    if (const auto* error = std::get_if<storage::StoreError>(&value)) throw std::runtime_error(error->code + ": " + error->message);
    return std::get<T>(std::move(value));
}
class Behaviour final : public ayotbi::engine::ProjectEngineBehaviour {
public:
    bool autoInitialiseDeviceManager() override { return false; }
    bool shouldOpenAudioInputByDefault() override { return false; }
    bool addSystemAudioIODeviceTypes() override { return false; }
};
class Properties final : public te::PropertyStorage {
public:
    explicit Properties(juce::File folder) : PropertyStorage("AyotbiRenderTest"), folder_(folder) {}
    juce::File getAppCacheFolder() override { return folder_; }
    juce::File getAppPrefsFolder() override { return folder_; }
private:
    juce::File folder_;
};
class Workflow final : public juce::Timer {
public:
    Workflow(juce::File plugin, std::function<void(bool, juce::String)> completion, bool handoffOnly = false)
        : plugin_(plugin), completion_(std::move(completion)), handoffOnly_(handoffOnly) { startTimerHz(50); }
    ~Workflow() override { stopTimer(); handoffController_.reset(); workspace_.reset(); session_.reset(); engine_.reset(); root_.deleteRecursively(); }
private:
    void prepare()
    {
        require(root_.createDirectory().wasOk(), "Cannot create render test folder");
        auto descriptions = stored(plugins::scanPlugin(plugin_)); require(descriptions.size() == 1, "Test plugin scan differs");
        registry_.emplace(plugins::pluginIdentity(descriptions.front()), descriptions.front());
        engine_ = std::make_unique<te::Engine>(std::make_unique<Properties>(root_.getChildFile("engine")), nullptr, std::make_unique<Behaviour>());
        for (const auto& [identity, description] : registry_) { (void) identity; engine_->getPluginManager().knownPluginList.addType(description); }
        const auto source = root_.getChildFile("source.wav"); juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(source.createOutputStream().release(), 48000, 2, 24, {}, 0));
        require(writer != nullptr, "Cannot create render source"); juce::AudioBuffer<float> audio(2, 96000);
        for (int channel = 0; channel < 2; ++channel) juce::FloatVectorOperations::fill(audio.getWritePointer(channel), 0.25f, 96000);
        require(writer->writeFromAudioSampleBuffer(audio, 0, 96000), "Cannot finish source WAV"); writer.reset();
        storage::ProjectStore store(song_.getFullPathName().toStdString()); const auto hash = stored(store.importContent(storage::ContentKind::audio, source.getFullPathName().toStdString()));
        project::Project model; model.id = "render-fixture"; model.name = "렌더 검증";
        for (const auto* id : { "a", "b", "bus" }) {
            project::Track track; track.name = id; if (std::string(id) == "bus") track.kind = project::TrackKind::bus;
            model.tracks.emplace(id, track); model.trackOrder.push_back(id); model.routes.emplace(std::string(id) + "-out", project::Route { id });
        }
        model.tracks.at("b").solo = true; model.tracks.at("a").pluginChain = { "gain-plugin" };
        model.plugins.emplace("gain-plugin", project::Plugin { project::PluginFormat::vst3, registry_.begin()->first });
        model.routes.at("a-out").destinationTrackId = "bus"; model.assets.emplace(hash, project::AudioAsset { 48000, 2, { 96000 } });
        model.audioClips.emplace("a-clip", project::AudioClip { "a", hash, {}, {}, { 96000 } });
        model.schemaVersion = 4;
        project::TakeGroup takes;
        takes.trackId = "b";
        takes.audioTakes.emplace("b-first", project::AudioClip { "b", hash, {}, {}, { 96000 } });
        takes.audioTakes.emplace("b-second", project::AudioClip { "b", hash, {}, {}, { 96000 }, {}, {}, -6 });
        takes.sections = { { "b-first", {}, { 1920 } }, { "b-second", { 1920 }, { 3840 } } };
        model.takeGroups.emplace("b-takes", std::move(takes));
        session_ = std::make_unique<session::ProjectSession>(model, "render-source", [this, store](const project::ProjectSnapshot& sourceSnapshot)
            -> storage::StoreResult<std::unique_ptr<session::ProjectRuntime>> {
            return std::unique_ptr<session::ProjectRuntime>(std::make_unique<engine::TracktionProjectRuntime>(*engine_, sourceSnapshot, store, registry_));
        });
        auto& runtime = dynamic_cast<engine::TracktionProjectRuntime&>(session_->runtime());
        for (auto* track : te::getAudioTracks(runtime.edit())) for (auto* candidate : track->pluginList) if (auto* external = dynamic_cast<te::ExternalPlugin*>(candidate)) {
            auto* processor = external->getAudioPluginInstance();
            if (handoffOnly_) {
                const auto change = probe::selectProbeParameter(*processor);
                require(change.has_value(), "The effect has no editable parameter for the handoff test");
                restoredParameter_ = change->parameter->getParameterID().toStdString();
                restoredParameterValue_ = change->value;
                nativeEditor_ = processor->hasEditor();
                initialLatency_ = processor->getLatencySamples();
                continue;
            }

            for (auto* parameter : processor->getParameters()) {
                if (parameter->getName(100) == "Gain") parameter->setValueNotifyingHost(0.8f);
                if (parameter->getName(100) == "Automation trim") parameter->setValueNotifyingHost(0.5f);
            }
        }
        const auto capture = stored(storage::captureProjectSnapshot(session_->editor(), runtime.pluginSnapshots()));
        documentHash_ = stored(storage::saveProjectSnapshot(capture, session_->editor().snapshot(), store, {})).documentHash;
        source_ = stored(store.load()).project;
    }
    void sample(const juce::File& file, double expected, double seconds = 0.5, std::optional<double> right = {})
    {
        juce::WavAudioFormat wav; std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(file.createInputStream().release(), true));
        require(reader != nullptr, "Cannot reopen output"); juce::AudioBuffer<float> audio(static_cast<int>(reader->numChannels), 4096);
        require(reader->read(&audio, 0, 4096, static_cast<juce::int64>(reader->sampleRate * seconds), true, true), "Cannot decode output samples");
        for (int channel = 0; channel < audio.getNumChannels(); ++channel) {
            const auto level = audio.getRMSLevel(channel, 0, audio.getNumSamples());
            const auto target = channel == 1 ? right.value_or(expected) : expected;
            require(std::abs(level - target) < 0.002, "Output sample level differs for " + file.getFileName().toStdString()
                + ": " + std::to_string(level) + " vs " + std::to_string(target));
        }
    }
    void verifySampleTiming()
    {
        auto file = root_.getChildFile("sample-timing-input.wav");
        juce::WavAudioFormat wav;
        auto stream = file.createOutputStream();
        require(stream != nullptr, "Cannot create sample timing source");
        std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(stream.release(), 48000, 1, 24, {}, 0));
        require(writer != nullptr, "Cannot write sample timing source");
        juce::AudioBuffer<float> input(1, 144000);
        constexpr double period = 2.0 * std::numbers::pi * 220.0 / 48000.0;
        for (int frame = 0; frame < input.getNumSamples(); ++frame) {
            const auto amplitude = frame < 24000 ? 0.0 : frame < 72000 ? 0.25 : 0.1;
            input.setSample(0, frame, static_cast<float>(amplitude * std::sin(period * frame)));
        }
        require(writer->writeFromAudioSampleBuffer(input, 0, input.getNumSamples()), "Cannot finish sample timing source");
        writer.reset();

        const auto sourceBytes = juce::SHA256(file);
        auto preview = stored(prepareSamplePreview(file, { 120.0, 90.0, 12 }, [] { return false; }));
        const auto previewFile = preview->getFile();
        auto previewInput = previewFile.createInputStream();
        require(previewInput != nullptr, "Cannot open matched preview");
        std::unique_ptr<juce::AudioFormatReader> previewReader(wav.createReaderFor(previewInput.release(), true));
        require(previewReader && previewReader->numChannels == 1 && previewReader->sampleRate == 48000
            && previewReader->lengthInSamples == 192000, "Matched preview missed source format or target duration");
        juce::AudioBuffer<float> sampleAudio(1, 12000);
        require(previewReader->read(&sampleAudio, 0, 12000, 48000, true, false), "Cannot decode the matched preview");
        int previewCrossings = 0;
        for (int frame = 1; frame < sampleAudio.getNumSamples(); ++frame)
            if (sampleAudio.getSample(0, frame - 1) <= 0 && sampleAudio.getSample(0, frame) > 0) ++previewCrossings;
        require(previewCrossings >= 103 && previewCrossings <= 117, "Matched preview did not transpose by one octave");
        previewReader.reset();
        preview.reset();
        require(!previewFile.exists() && juce::SHA256(file) == sourceBytes, "Matched preview changed the source or leaked its WAV");
        const auto cancelled = prepareSamplePreview(file, { 120.0, 90.0, 12 }, [] { return true; });
        require(std::holds_alternative<storage::StoreError>(cancelled), "Cancelled preview produced audio");

        auto folder = root_.getChildFile("sample-timing-song");
        storage::ProjectStore store(folder.getFullPathName().toStdString());
        const auto hash = stored(store.importContent(storage::ContentKind::audio, file.getFullPathName().toStdString()));
        project::Project model;
        model.id = "sample-timing";
        model.schemaVersion = project::audioSampleProjectSchema;
        model.tempoMap.push_back({ "slower", { 4800 }, 90 });
        model.timeSignatures = { { "five", {}, 5, 4 }, { "seven", { 4800 }, 7, 8 } };
        model.trackOrder = { "audio" };
        model.tracks.emplace("audio", project::Track { "Sample" });
        model.routes.emplace("output", project::Route { "audio" });
        model.assets.emplace(hash, project::AudioAsset { 48000, 1, { 144000 } });
        model.audioClips.emplace("sample", project::AudioClip { "audio", hash, { 3840 }, { 24000 }, { 96000 },
            {}, {}, 0.0, 120.0, 12 });
        const auto saved = stored(store.save({ std::make_shared<const project::Project>(model), "sample-timing", 0 }, {}));
        require(stored(store.load()).project == model, "Opening sample timing changed the document");

        project::RenderSettings settings;
        settings.endSeconds = 5.0;
        const auto result = stored(render::exportProject(folder, saved.documentHash, {}, settings, root_, [] { return false; }, progress_));
        require(result.source == model && result.plan.frames == 240000, "Sample timing export lost source or duration");
        std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(result.folder.getChildFile("mix.wav").createInputStream().release(), true));
        require(reader != nullptr, "Cannot read captured sample timing render");
        juce::AudioBuffer<float> output(2, 240000);
        require(reader->read(&output, 0, 240000, 0, true, true), "Cannot decode sample timing render");
        const auto rms = [&](double time) { return output.getRMSLevel(0, static_cast<int>(time * 48000), 4800); };
        require(rms(1.8) < 0.002 && rms(2.18) > 0.12 && rms(3.01) > 0.12
            && rms(3.5) > 0.045 && rms(3.5) < 0.1 && rms(4.25) > 0.045 && rms(4.6) < 0.002,
            "WAV window/rate did not follow offset, variable tempo and meter: "
                + std::to_string(rms(1.8)) + ", " + std::to_string(rms(2.18)) + ", " + std::to_string(rms(3.01))
                + ", " + std::to_string(rms(3.5)) + ", " + std::to_string(rms(4.25)) + ", " + std::to_string(rms(4.6)));
        int positiveCrossings = 0;
        for (int frame = 120001; frame < 132000; ++frame)
            if (output.getSample(0, frame - 1) <= 0 && output.getSample(0, frame) > 0) ++positiveCrossings;
        require(positiveCrossings >= 103 && positiveCrossings <= 117, "Octave transposition did not render near 440 Hz");

        const auto rearrangedFolder = root_.getChildFile("reordered-section");
        storage::ProjectStore rearrangedStore(rearrangedFolder.getFullPathName().toStdString());
        require(stored(rearrangedStore.importContent(storage::ContentKind::audio, file.getFullPathName().toStdString())) == hash,
            "Arrangement fixture changed the audio asset");
        project::Editor arrangement(model, "form-render");
        auto move = project::planSongFormEdit(model, { project::SongFormAction::move, { { 4800 }, { 8160 } }, {} },
            [] { return juce::Uuid().toString().toStdString(); });
        require(std::holds_alternative<project::Apply>(move)
            && arrangement.execute({ "move", "form-render", 0, std::get<project::Apply>(std::move(move)) }).accepted,
            "Moving a 7/8 section with a tempo-following clip failed");
        const auto reordered = stored(rearrangedStore.save(arrangement.snapshot(), {}));
        const auto reopened = stored(rearrangedStore.load());
        require(reopened.project == *arrangement.snapshot().project, "Reopening lost the reordered section");
        const auto reorderedWav = stored(render::exportProject(rearrangedFolder, reordered.documentHash,
            {}, settings, root_, [] { return false; }, progress_));
        std::unique_ptr<juce::AudioFormatReader> reorderedReader(wav.createReaderFor(
            reorderedWav.folder.getChildFile("mix.wav").createInputStream().release(), true));
        require(reorderedReader && reorderedReader->read(&output, 0, 240000, 0, true, true), "Cannot decode the reordered WAV");
        require(rms(0.5) > 0.12 && rms(2.6) < 0.002 && rms(4.5) > 0.12 && reorderedWav.source == reopened.project,
            "Rendered section did not preserve clip audio and time-map order");

        model.schemaVersion = project::clipLoopProjectSchema;
        auto& repeated = model.audioClips.at("sample");
        repeated.sourceLength = { 24000 };
        repeated.loop = project::ClipLoop<project::Samples> { { 12000 }, { 84000 } };
        auto previousDocumentHash = saved.documentHash;
        for (const bool followsTempo : { true, false }) {
            if (!followsTempo) {
                repeated.sourceBpm.reset();
                repeated.transposeSemitones = 0;
            }
            const auto repeatedSave = stored(store.save(
                { std::make_shared<const project::Project>(model), "sample-timing", followsTempo ? 1u : 2u }, previousDocumentHash));
            previousDocumentHash = repeatedSave.documentHash;
            require(stored(store.load()).project == model, "Audio loop phase or length did not survive reopen");

            const auto loopOutput = stored(render::exportProject(folder, repeatedSave.documentHash, {}, settings, root_, [] { return false; }, progress_));
            std::unique_ptr<juce::AudioFormatReader> loopReader(wav.createReaderFor(
                loopOutput.folder.getChildFile("mix.wav").createInputStream().release(), true));
            require(loopReader && loopReader->read(&output, 0, 240000, 0, true, true), "Cannot decode repeated audio render");
            require(rms(1.8) < 0.002 && rms(2.1) > 0.12 && rms(3.2) > 0.12
                && rms(followsTempo ? 3.9 : 3.55) > 0.12 && rms(followsTempo ? 4.3 : 3.85) < 0.002,
                followsTempo ? "Beat-based audio loop did not repeat its source window" : "Time-based audio loop did not repeat its source window");
        }
    }

    void verifyManualWarp()
    {
        constexpr int rate = 48000;
        constexpr int frames = 2 * rate;
        auto file = root_.getChildFile("warp-source.wav");
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(file.createOutputStream().release(), rate, 1, 24, {}, 0));
        require(writer != nullptr, "Cannot write warp source");
        juce::AudioBuffer<float> input(1, frames);
        input.clear();
        for (const int centre : { 19200, 52800, 76800 }) {
            for (int i = -960; i < 960; ++i) {
                const auto envelope = 1.0 - std::abs(i) / 960.0;
                input.setSample(0, centre + i, static_cast<float>(envelope * std::sin(2.0 * std::numbers::pi * 440.0 * i / rate)));
            }
        }
        require(writer->writeFromAudioSampleBuffer(input, 0, frames), "Cannot finish warp WAV");
        writer.reset();

        const auto folder = root_.getChildFile("warp-song");
        storage::ProjectStore store(folder.getFullPathName().toStdString());
        const auto hash = stored(store.importContent(storage::ContentKind::audio, file.getFullPathName().toStdString()));
        project::Project model;
        model.id = "manual-warp";
        model.trackOrder = { "drums" };
        model.tracks.emplace("drums", project::Track { "Drums" });
        model.routes.emplace("out", project::Route { "drums" });
        model.assets.emplace(hash, project::AudioAsset { rate, 1, { frames } });
        model.audioClips.emplace("take", project::AudioClip { "drums", hash, {}, {}, { frames } });
        project::Editor editor(model, "warp");
        const auto mark = [&](int source, int target) {
            const auto snapshot = editor.snapshot();
            auto planned = project::planWarpMarker(*snapshot.project, "take", { source }, project::Ticks { target });
            require(std::holds_alternative<project::Apply>(planned)
                && editor.execute({ std::to_string(source), "warp", snapshot.revision, std::get<project::Apply>(std::move(planned)) }).accepted,
                "Cannot place warp marker at " + std::to_string(source));
        };
        mark(19200, 768);
        mark(76800, 3072);
        mark(52800, 1920);
        const auto saved = stored(store.save(editor.snapshot(), {}));
        storage::RecoveryRecord record;
        record.source = editor.snapshot();
        record.baseDocumentHash = saved.documentHash;
        storage::RecoveryStore recoveries(storage::filePath(folder));
        const auto draft = stored(recoveries.save(record));
        require(*stored(recoveries.read(draft.sequence)).source.project == *editor.snapshot().project,
            "Recovering a draft lost manual warp markers");

        const auto packedFolder = root_.getChildFile("packed-warp");
        storage::ProjectStore packed(stored(store.pack(storage::filePath(packedFolder), saved.documentHash)));
        auto reopened = stored(packed.load());
        require(reopened.project == *editor.snapshot().project, "Packing and reopening lost warp markers");
        require(juce::SHA256(storage::juceFile(packed.contentPath(storage::ContentKind::audio, hash))) == juce::SHA256(file),
            "Packing warp markers changed the source audio");
        const auto energyCentre = [](const juce::AudioBuffer<float>& audio, int centre) {
            double energy = 0.0, moment = 0.0;
            for (int i = centre - 8200; i < centre + 8200; ++i) {
                const auto sample = audio.getSample(0, i);
                const double power = sample * sample;
                energy += power;
                moment += power * i;
            }
            require(energy > 1.0, "Warped stroke disappeared near frame " + std::to_string(centre));
            return moment / energy;
        };
        auto hashOnDisk = saved.documentHash;
        const auto verify = [&](double duration) {
            project::RenderSettings settings;
            settings.endSeconds = duration;
            const auto result = stored(render::exportProject(packedFolder, hashOnDisk, {}, settings, root_, [] { return false; }, progress_));
            std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(result.folder.getChildFile("mix.wav").createInputStream().release(), true));
            const int count = static_cast<int>(std::ceil(duration * rate));
            juce::AudioBuffer<float> exported(2, count);
            require(reader && reader->read(&exported, 0, count, 0, true, true), "Cannot decode warped output");
            const auto live = capturePlayback(reopened.project, packed, {}, (count + 255) / 256);
            for (const int tick : { 768, 1920, 3072 }) {
                const int expected = static_cast<int>(std::round(project::secondsAtTicks(reopened.project, { tick }) * rate));
                const auto offlineCentre = energyCentre(exported, expected);
                const auto playbackCentre = energyCentre(live, expected);
                const auto timing = "Warp stroke at " + std::to_string(expected) + " rendered at " + std::to_string(offlineCentre)
                    + " and played at " + std::to_string(playbackCentre);
                juce::Logger::writeToLog(timing);
                require(std::abs(offlineCentre - expected) < 1 && std::abs(playbackCentre - expected) < 1
                    && std::abs(playbackCentre - offlineCentre) < 1, timing);
            }
        };
        verify(2.0);
        reopened.project.tempoMap.push_back({ "slow", { 960 }, 90.0 });
        hashOnDisk = stored(packed.save({ std::make_shared<const project::Project>(reopened.project), "tempo-edit", 1 }, hashOnDisk)).documentHash;
        verify(2.5);
    }

    juce::AudioBuffer<float> capturePlayback(const project::Project& model, const storage::ProjectStore& store,
        const engine::PluginRegistry& registry, int blocks)
    {
        te::Engine liveEngine(std::make_unique<Properties>(root_.getChildFile("live-" + juce::String(model.id))), nullptr,
            std::make_unique<Behaviour>());
        for (const auto& [id, description] : registry) {
            (void)id;
            liveEngine.getPluginManager().knownPluginList.addType(description);
        }

        constexpr int blockSize = 256;
        constexpr double rate = 48000.0;
        auto& hosted = liveEngine.getDeviceManager().getHostedAudioDeviceInterface();
        te::HostedAudioDeviceInterface::Parameters device;
        device.sampleRate = rate;
        device.blockSize = blockSize;
        device.outputChannels = 2;
        hosted.initialise(device);
        hosted.prepareToPlay(rate, blockSize);
        engine::flushDeviceUpdates(liveEngine);

        const project::ProjectSnapshot snapshot { std::make_shared<const project::Project>(model), "live", 0 };
        engine::TracktionProjectRuntime native(liveEngine, snapshot, store, registry);
        auto& edit = native.edit();
        auto& transport = edit.getTransport();
        transport.ensureContextAllocated();
        edit.dispatchPendingUpdatesSynchronously();

        juce::AudioBuffer<float> captured(2, blocks * blockSize);
        transport.play(false);
        std::thread audio([&] {
            juce::AudioBuffer<float> block(2, blockSize);
            juce::MidiBuffer midi;
            auto next = std::chrono::steady_clock::now();
            for (int offset = 0; offset < captured.getNumSamples(); offset += blockSize) {
                block.clear();
                midi.clear();
                hosted.processBlock(block, midi);
                for (int channel = 0; channel < 2; ++channel)
                    captured.copyFrom(channel, offset, block, channel, 0, blockSize);

                next += std::chrono::microseconds(5333);
                std::this_thread::sleep_until(next);
            }
        });
        audio.join();
        transport.stop(false, false);

        return captured;
    }

    void verifyLiveSidechain(const project::Project& model, const storage::ProjectStore& store,
        const engine::PluginRegistry& registry)
    {
        const auto captured = capturePlayback(project::isolateRenderTrack(model, "carrier"), store, registry, 304);
        for (int channel = 0; channel < 2; ++channel) {
            require(std::abs(captured.getRMSLevel(channel, 24000, 4096) - 0.0625) < 0.002,
                "Hosted solo playback lost sidechain detection or leaked the key");
            require(std::abs(captured.getRMSLevel(channel, 67200, 4096) - 0.25) < 0.002,
                "Hosted solo playback did not restore full gain after the key ended");
        }
    }

    void verifySidechain()
    {
        const auto descriptions = stored(plugins::scanPlugin(juce::File(AYOTBI_TEST_SIDECHAIN_BUNDLE)));
        require(descriptions.size() == 1, "Sidechain test plugin scan differs");
        const auto identity = plugins::pluginIdentity(descriptions.front());
        const engine::PluginRegistry registry { { identity, descriptions.front() } };
        const auto folder = root_.getChildFile("sidechain-song");
        storage::ProjectStore store(folder.getFullPathName().toStdString());
        const auto hash = stored(store.importContent(storage::ContentKind::audio,
            root_.getChildFile("source.wav").getFullPathName().toStdString()));

        project::Project model;
        model.id = "sidechain-test";
        model.schemaVersion = project::sidechainProjectSchema;
        model.trackOrder = { "carrier", "pulse", "key" };
        model.tracks.emplace("carrier", project::Track { "Carrier" });
        model.tracks.emplace("pulse", project::Track { "Pulse" });
        model.tracks.emplace("key", project::Track { "Key bus", project::TrackKind::bus });
        model.tracks.at("carrier").pluginChain.push_back("sidechain");
        model.routes.emplace("carrier-out", project::Route { "carrier" });
        model.routes.emplace("pulse-out", project::Route { "pulse", "key" });
        model.routes.emplace("key-out", project::Route { "key" });
        model.assets.emplace(hash, project::AudioAsset { 48000, 2, { 96000 } });
        model.audioClips.emplace("carrier-clip", project::AudioClip { "carrier", hash, {}, {}, { 96000 } });
        model.audioClips.emplace("pulse-clip", project::AudioClip { "pulse", hash, {}, {}, { 48000 } });
        auto& processor = model.plugins.emplace("sidechain", project::Plugin { project::PluginFormat::vst3, identity }).first->second;

        engine_->getPluginManager().knownPluginList.addType(descriptions.front());
        {
            project::Editor editor(model, "sidechain-plugin-state");
            const auto snapshot = editor.snapshot();
            engine::TracktionProjectRuntime native(*engine_, snapshot, store, registry);
            const auto capture = stored(storage::captureProjectSnapshot(editor, native.pluginSnapshots()));
            const auto materialised = stored(storage::materialiseProjectSnapshot(capture, snapshot, store));
            processor.stateHash = materialised.project->plugins.at("sidechain").stateHash;
        }

        project::RenderSettings settings;
        settings.endSeconds = 2.0;
        settings.stems = { "carrier" };
        std::optional<std::string> previousHash;
        std::uint64_t revision = 0;
        const auto render = [&] {
            const auto saved = stored(store.save({ std::make_shared<const project::Project>(model), "sidechain", revision++ }, previousHash));
            previousHash = saved.documentHash;
            require(stored(store.load()).project == model, "Sidechain model changed on reopen");

            return stored(render::exportProject(folder, saved.documentHash, registry, settings, root_, [] { return false; }, progress_));
        };

        const auto unconnected = render();
        sample(unconnected.folder.getChildFile("stem-carrier.wav"), 0.25);

        processor.sidechainSource = "key";
        const auto connected = render();
        sample(connected.folder.getChildFile("mix.wav"), 0.3125);
        sample(connected.folder.getChildFile("stem-carrier.wav"), 0.0625);
        sample(connected.folder.getChildFile("stem-carrier.wav"), 0.25, 1.5);
        verifyLiveSidechain(model, store, registry);

        storage::RecoveryStore recovery(folder.getFullPathName().toStdString());
        storage::RecoveryRecord draft;
        draft.source = { std::make_shared<const project::Project>(model), "sidechain", revision };
        const auto checkpoint = stored(recovery.save(draft));
        require(*stored(recovery.read(checkpoint.sequence)).source.project == model,
            "Recovery checkpoint lost the connected sidechain");

        model.tracks.at("key").muted = true;
        const auto muted = render();
        sample(muted.folder.getChildFile("mix.wav"), 0.0625);

        model.tracks.at("key").enabled = false;
        const auto disabled = render();
        sample(disabled.folder.getChildFile("mix.wav"), 0.25);
    }

    void verifyMultiOutput()
    {
        const auto descriptions = stored(plugins::scanPlugin(juce::File(AYOTBI_TEST_MULTI_OUTPUT_BUNDLE)));
        require(descriptions.size() == 1 && descriptions.front().isInstrument, "Multichannel VST3 instrument scan differs");
        const auto identity = plugins::pluginIdentity(descriptions.front());
        const engine::PluginRegistry registry { { identity, descriptions.front() } };
        const auto folder = root_.getChildFile("instrument-output-song");
        storage::ProjectStore store(folder.getFullPathName().toStdString());

        project::Project model;
        model.id = "multi-output-test";
        model.schemaVersion = project::instrumentOutputProjectSchema;
        model.trackOrder = { "keys", "aux-stereo", "aux-mono" };
        auto& keys = model.tracks.emplace("keys", project::Track { "Keys", project::TrackKind::midi }).first->second;
        keys.gainDb = -6;
        keys.pluginChain.push_back("instrument");
        model.tracks.emplace("aux-stereo", project::Track { "Stereo output", project::TrackKind::bus });
        model.tracks.emplace("aux-mono", project::Track { "Mono output", project::TrackKind::bus });
        for (const auto& track : model.trackOrder)
            model.routes.emplace(track + "-out", project::Route { track });

        model.patterns.emplace("phrase", project::Pattern { { 1920 }, { { "note", { {}, { 1920 }, 60, 100 } } } });
        model.midiClips.emplace("clip", project::MidiClip { "keys", "phrase", {}, {}, { 1920 } });
        auto& instrument = model.plugins.emplace("instrument", project::Plugin { project::PluginFormat::vst3, identity }).first->second;
        engine_->getPluginManager().knownPluginList.addType(descriptions.front());
        {
            project::Editor editor(model, "multi-output-state");
            const auto snapshot = editor.snapshot();
            engine::TracktionProjectRuntime native(*engine_, snapshot, store, registry);
            const auto capture = stored(storage::captureProjectSnapshot(editor, native.pluginSnapshots()));
            instrument.stateHash = stored(storage::materialiseProjectSnapshot(capture, snapshot, store)).project->plugins.at("instrument").stateHash;
        }

        project::RenderSettings settings;
        settings.endSeconds = 2.0;
        const auto saved = stored(store.save({ std::make_shared<const project::Project>(model), "multi-output", 0 }, {}));
        const auto mainOnly = stored(render::exportProject(folder, saved.documentHash, registry, settings, root_, [] { return false; }, progress_));
        const auto mainLevel = 0.1 * std::pow(10.0, -6.0 / 20.0);
        sample(mainOnly.folder.getChildFile("mix.wav"), mainLevel);

        model.routes.emplace("aux-one", project::Route { "keys", "aux-stereo", project::RouteKind::instrumentOutput, 0, false,
            project::InstrumentOutput { "instrument", 1 } });
        model.routes.emplace("aux-two", project::Route { "keys", "aux-mono", project::RouteKind::instrumentOutput, 0, false,
            project::InstrumentOutput { "instrument", 2 } });
        const auto routed = stored(store.save({ std::make_shared<const project::Project>(model), "multi-output", 1 }, saved.documentHash));
        require(stored(store.load()).project == model, "Output bindings did not survive reopen");

        settings.stems = model.trackOrder;
        const auto rendered = stored(render::exportProject(folder, routed.documentHash, registry, settings, root_, [] { return false; }, progress_));
        sample(rendered.folder.getChildFile("mix.wav"), mainLevel + 0.25, 0.5, mainLevel + 0.275);
        sample(rendered.folder.getChildFile("stem-keys.wav"), mainLevel);
        sample(rendered.folder.getChildFile("stem-aux-stereo.wav"), 0.2, 0.5, 0.225);
        sample(rendered.folder.getChildFile("stem-aux-mono.wav"), 0.05);
        sample(rendered.folder.getChildFile("mix.wav"), 0, 1.5);

        settings.endSeconds = 0.5;
        settings.tailSeconds = 0.5;
        settings.stems.clear();
        const auto tail = stored(render::exportProject(folder, routed.documentHash, registry, settings, root_, [] { return false; }, progress_));
        sample(tail.folder.getChildFile("mix.wav"), mainLevel + 0.25, 0.25, mainLevel + 0.275);
        sample(tail.folder.getChildFile("mix.wav"), 0, 0.75);

        const auto sine = stored(plugins::scanPlugin(plugins::bundledSine()));
        require(sine.size() == 1, "Bundled release fixture is unavailable");
        const auto sineIdentity = plugins::pluginIdentity(sine.front());
        const engine::PluginRegistry sineRegistry { { sineIdentity, sine.front() } };
        engine_->getPluginManager().knownPluginList.addType(sine.front());
        model.routes.erase("aux-one");
        model.routes.erase("aux-two");
        model.tracks.at("keys").gainDb = 0;
        model.patterns.at("phrase").controls.emplace("sustain", project::MidiControl { {}, 64, 127, 0 });
        model.plugins.at("instrument") = project::Plugin { project::PluginFormat::vst3, sineIdentity };
        {
            project::Editor editor(model, "tail-release-state");
            const auto snapshot = editor.snapshot();
            engine::TracktionProjectRuntime native(*engine_, snapshot, store, sineRegistry);
            const auto capture = stored(storage::captureProjectSnapshot(editor, native.pluginSnapshots()));
            model = *stored(storage::materialiseProjectSnapshot(capture, snapshot, store)).project;
        }
        const auto sineSaved = stored(store.save({ std::make_shared<const project::Project>(model), "multi-output", 2 }, routed.documentHash));
        const auto released = stored(render::exportProject(folder, sineSaved.documentHash, sineRegistry, settings, root_, [] { return false; }, progress_));
        const auto mix = released.folder.getChildFile("mix.wav");
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(mix.createInputStream().release(), true));
        juce::AudioBuffer<float> tailRelease(2, 240);
        require(reader && reader->read(&tailRelease, 0, 240, 24120, true, true) && tailRelease.getRMSLevel(0, 0, 240) > 0.01f,
            "MIDI input cutoff truncated the instrument release");
        sample(mix, 0, 0.75);
    }

    void verifyOutputFinishing()
    {
        project::RenderSettings settings;
        settings.endSeconds = 0.501337;
        settings.tailSeconds = 0.25;
        settings.bitDepth = 16;
        const auto output = [&] {
            return stored(render::exportProject(song_, documentHash_, registry_, settings, root_, [] { return false; }, progress_));
        };

        const auto withTail = output();
        require(withTail.plan.frames == 36064 && withTail.plan.settings.tailSeconds == 0.25,
            "Tail duration or sample quantization changed");
        sample(withTail.folder.getChildFile("mix.wav"), 0.25, 0.3);
        sample(withTail.folder.getChildFile("mix.wav"), 0, 0.6);

        const auto levels = [&](const juce::File& file, std::int64_t position) {
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(file.createInputStream().release(), true));
            juce::AudioBuffer<float> audio(2, 4096);
            require(reader && reader->read(&audio, 0, 4096, position, true, true), "Cannot read PCM output");
            return audio.findMinMax(0, 0, 4096);
        };
        require(levels(withTail.folder.getChildFile("mix.wav"), 26880) == juce::Range<float> {},
            "Later source material entered the silent tail");

        settings.normalisePeak = true;
        settings.dither = true;
        const auto finished = output();
        require(finished.plan.settings.normalisePeak && finished.plan.settings.dither
            && render::verifyPackage(finished.folder).plan.settings == finished.plan.settings, "Output finishing settings did not round-trip");
        sample(finished.folder.getChildFile("mix.wav"), 0.887, 0.3);
        const auto reference = levels(withTail.folder.getChildFile("mix.wav"), 14400).getLength();
        const auto noise = levels(finished.folder.getChildFile("mix.wav"), 14400).getLength();
        // Tracktion shapes dither with a two-sample feedback filter. Its peak-to-peak bound is five PCM steps.
        require(reference == 0 && noise > 0 && noise <= 5.0f / 32768, "PCM dither was absent or exceeded the noise range: "
            + std::to_string(reference * 32768) + " undithered steps, " + std::to_string(noise * 32768) + " dithered steps");
    }

    void verifyLosslessOutputs()
    {
        const auto cacheFolder = root_.getChildFile("lossless-listening");
        storage::ProjectStore cache(cacheFolder.getFullPathName().toStdString());
        for (const auto format : { project::RenderFormat::aiff, project::RenderFormat::flac }) {
            project::RenderSettings settings;
            settings.endSeconds = 1.0;
            settings.format = format;
            settings.bitDepth = format == project::RenderFormat::aiff ? 24 : 16;
            settings.stems = { "a" };
            const auto result = stored(render::exportProject(song_, documentHash_, registry_, settings, root_, [] { return false; }, progress_));
            losslessPackages_.push_back(result.folder);
            const auto ext = format == project::RenderFormat::aiff ? "aiff" : "flac";
            const auto manifest = nlohmann::json::parse(result.folder.getChildFile("render.json").loadFileAsString().toStdString());
            require(manifest.at("version") == render::multiFormatRenderPackageVersion && result.listeningFile().hasFileExtension(ext)
                && !result.folder.getChildFile("mix.wav").exists()
                && render::verifyPackage(result.folder).plan.settings.format == format
                && result.sourceDocumentHash == documentHash_, "Lossless format version, name, or provenance differs");

            const auto verifySamples = [&](const juce::File& file, double level) {
                auto decoder = render::outputFormat(format);
                auto stream = file.createInputStream();
                require(stream != nullptr, "Cannot open lossless output");
                std::unique_ptr<juce::AudioFormatReader> reader(decoder->createReaderFor(stream.release(), true));
                juce::AudioBuffer<float> audio(2, 4096);
                require(reader && reader->lengthInSamples == 48000 && reader->bitsPerSample == settings.bitDepth
                    && reader->read(&audio, 0, audio.getNumSamples(), 24000, true, true), "Cannot decode lossless audio");
                for (int channel = 0; channel < 2; ++channel)
                    require(std::abs(audio.getRMSLevel(channel, 0, audio.getNumSamples()) - level) < 0.001,
                        "Lossless render samples differ");
            };
            verifySamples(result.listeningFile(), 0.25);
            verifySamples(result.folder.getChildFile("stem-a." + juce::String(ext)), 0.1);
            const auto hash = stored(render::importForListening(result, cache));
            require(hash != result.listeningHash, "Listening cache was not converted to canonical WAV");
            sample(juce::File(cache.contentPath(storage::ContentKind::audio, hash).string()), 0.25);

            const project::ProjectSnapshot source { std::make_shared<const project::Project>(result.source), "lossless-listening", 0 };
            engine::TracktionProjectRuntime native(*engine_, source, cache, {}, render::playbackModel(result, hash));
            require(native.pluginSnapshots().runtime().identity.projectId == result.source.id,
                "Converted playback did not retain the original source identity");
        }
    }

    void verifyMixingStems()
    {
        auto model = source_;
        const auto parent = root_.getChildFile("mixing-stems");
        storage::ProjectStore store(parent.getFullPathName().toStdString());
        storage::ProjectStore original(song_.getFullPathName().toStdString());
        for (const auto& [hash, asset] : model.assets) {
            (void) asset;
            const auto file = original.contentPath(storage::ContentKind::audio, hash);
            require(stored(store.importContent(storage::ContentKind::audio, file)) == hash, "Mixing stem fixture media differs");
        }
        const auto effect = model.plugins.at("gain-plugin");
        const auto state = original.contentPath(storage::ContentKind::pluginState, *effect.stateHash);
        require(stored(store.importContent(storage::ContentKind::pluginState, state)) == *effect.stateHash, "Mixing stem fixture state differs");

        model.masterGainDb = -20;
        model.tracks.at("a").gainDb = -6;
        model.tracks.at("bus").gainDb = -6;
        model.plugins.emplace("return-effect", effect);
        model.tracks.at("bus").pluginChain = { "return-effect" };
        model.routes.at("a-out").destinationTrackId.reset();
        model.routes.at("a-out").gainDb = -18;
        model.routes.at("bus-out").gainDb = -18;
        model.routes.emplace("a-send", project::Route { "a", "bus", project::RouteKind::send, -6, true });

        project::RenderSettings settings;
        settings.beginSeconds = 0.125;
        settings.endSeconds = 1.125;
        settings.mixingStems = project::MixingStems { "a", "bus" };
        const auto saved = stored(store.save({ std::make_shared<const project::Project>(model), "mixing-stems", 0 }, {}));
        const auto rendered = stored(render::exportProject(parent, saved.documentHash, registry_, settings, root_, {}, progress_));
        const double minusSixDb = std::pow(10.0, -6.0 / 20.0);
        const double processed = 0.1 * minusSixDb;
        const double preFaderReturn = 0.1 * minusSixDb * 0.4 * minusSixDb;
        const auto manifest = nlohmann::json::parse(rendered.folder.getChildFile("render.json").loadFileAsString().toStdString());
        require(rendered.source == model && rendered.plan.firstFrame == 6000 && rendered.plan.frames == 48000
            && rendered.listeningFile().getFileName() == "processed-a.wav"
            && manifest.at("version") == render::mixingStemsRenderPackageVersion && manifest.at("outputs").size() == 3,
            "Mixing stem manifest, source or alignment differs");
        sample(rendered.folder.getChildFile("dry-a.wav"), 0.25, 0.5);
        sample(rendered.folder.getChildFile("processed-a.wav"), processed, 0.5);
        sample(rendered.folder.getChildFile("return-bus.wav"), preFaderReturn, 0.5);
        require(!rendered.folder.getChildFile("mix.wav").exists(), "Mixed master signal was included in the delivery");

        model.masterGainDb = -30;
        model.routes.at("a-send").preFader = false;
        const auto postSaved = stored(store.save({ std::make_shared<const project::Project>(model), "mixing-stems", 1 }, saved.documentHash));
        const auto post = stored(render::exportProject(parent, postSaved.documentHash, registry_, settings, root_, {}, progress_));
        sample(post.folder.getChildFile("dry-a.wav"), 0.25, 0.5);
        sample(post.folder.getChildFile("processed-a.wav"), processed, 0.5);
        sample(post.folder.getChildFile("return-bus.wav"), preFaderReturn * minusSixDb, 0.5);
        juce::WavAudioFormat wav;
        for (const auto* file : { "dry-a.wav", "processed-a.wav" }) {
            std::unique_ptr<juce::AudioFormatReader> first(wav.createReaderFor(
                rendered.folder.getChildFile(file).createInputStream().release(), true));
            std::unique_ptr<juce::AudioFormatReader> second(wav.createReaderFor(
                post.folder.getChildFile(file).createInputStream().release(), true));
            const auto frames = static_cast<int>(rendered.plan.frames);
            juce::AudioBuffer<float> before(2, frames), after(2, frames);
            require(first && second && first->read(&before, 0, frames, 0, true, true)
                && second->read(&after, 0, frames, 0, true, true), "Cannot read mixing stem PCM");
            for (int channel = 0; channel < 2; ++channel) {
                const auto* samples = before.getReadPointer(channel);
                require(std::equal(samples, samples + frames, after.getReadPointer(channel)),
                    "Master gain or send tap changed the track stem PCM");
            }
        }
    }

    void exports()
    {
        prepare();
        verifyOutputFinishing();
        verifyLosslessOutputs();
        verifySampleTiming();
        verifyManualWarp();
        verifySidechain();
        verifyMultiOutput();
        verifyMixingStems();
        const auto before = session_->editor().snapshot(); auto* runtime = &session_->runtime();
        project::RenderSettings settings; settings.endSeconds = 2; settings.stems = { "a", "b", "bus" };
        full_ = stored(render::exportProject(song_, documentHash_, registry_, settings, root_, [] { return false; }, progress_));
        require(full_.source == source_ && full_.sourceDocumentHash == documentHash_
            && full_.plan.frames == 96000 && progress_.load() == 1, "Export identity/length differs");
        sample(full_.folder.getChildFile("mix.wav"), 0.25); sample(full_.folder.getChildFile("stem-a.wav"), 0.1);
        sample(full_.folder.getChildFile("stem-b.wav"), 0.25);
        sample(full_.folder.getChildFile("stem-b.wav"), 0.25 * std::pow(10.0, -6.0 / 20.0), 1.5); sample(full_.folder.getChildFile("stem-bus.wav"), 0.1);
        {
            storage::ProjectStore cache(root_.getChildFile("listening").getFullPathName().toStdString());
            stored(cache.importContent(storage::ContentKind::audio, full_.folder.getChildFile("mix.wav").getFullPathName().toStdString()));
            project::ProjectSnapshot source { std::make_shared<const project::Project>(source_), "render-listening", 0 };
            engine::TracktionProjectRuntime listening(*engine_, source, cache, {}, render::playbackModel(full_, full_.listeningHash));
            require(listening.pluginSnapshots().runtime().identity.projectId == source_.id
                && std::holds_alternative<storage::StoreError>(listening.pluginSnapshots().capture("gain-plugin")), "Listening lost identity or captured absent plugin");
            auto& edit = listening.edit(); te::Renderer::Parameters parameters(edit); const auto output = root_.getChildFile("listening.wav");
            parameters.destFile = output; parameters.audioFormat = engine_->getAudioFileFormatManager().getWavFormat();
            parameters.sampleRateForAudio = 48000; parameters.bitDepth = 24; parameters.canRenderInMono = false;
            parameters.time = { tracktion::TimePosition::fromSeconds(0), tracktion::TimePosition::fromSeconds(2) };
            parameters.tracksToDo = te::toBitSet(te::getAllTracks(edit)); parameters.useMasterPlugins = true;
            {
                te::Edit::ScopedRenderStatus rendering(edit, true); te::Renderer::RenderTask task("Listening validation", parameters, nullptr, nullptr);
                const auto deadline = juce::Time::getMillisecondCounterHiRes() + 15000;
                while (task.runJob() == juce::ThreadPoolJob::jobNeedsRunningAgain)
                    require(task.errorMessage.isEmpty() && juce::Time::getMillisecondCounterHiRes() < deadline, "Listening render failed");
                require(task.errorMessage.isEmpty(), "Listening render failed");
            }
            sample(output, 0.25);
        }
        require(before.project == session_->editor().snapshot().project && &session_->runtime() == runtime && !session_->editor().canUndo(), "Export changed live edit/Undo");
        storage::ProjectStore store(song_.getFullPathName().toStdString()); require(stored(store.load()).documentHash == documentHash_, "Export modified source document");
        for (const int depth : { 16, 32 }) {
            settings.bitDepth = depth; settings.channels = depth == 16 ? 1 : 2; settings.sampleRateHz = depth == 16 ? 44100 : 96000;
            settings.beginSeconds = 0.125001; settings.endSeconds = 1.125004; settings.stems.clear();
            const auto result = stored(render::exportProject(song_, documentHash_, registry_, settings, root_, [] { return false; }, progress_));
            sample(result.folder.getChildFile("mix.wav"), 0.25); require(result.plan.frames == settings.sampleRateHz, "Partial range frames differ");
        }
        settings = {}; settings.endSeconds = 2;
        require(std::holds_alternative<storage::StoreError>(render::exportProject(song_, "stale", registry_, settings, root_, {}, progress_)), "Stale document rendered");
        const auto soloed = stored(render::exportProject(song_, documentHash_, {}, settings, root_, {}, progress_));
        sample(soloed.listeningFile(), 0.25);
        settings.stems = { "a" };
        require(std::holds_alternative<storage::StoreError>(render::exportProject(song_, documentHash_, {}, settings, root_, {}, progress_)),
            "Stem using a missing plugin silently rendered");
        settings.stems.clear();
        progress_.store(0); settings.endSeconds = 600;
        const auto cancelled = render::exportProject(song_, documentHash_, registry_, settings, root_, [&] { return progress_.load() > 0; }, progress_);
        require(std::holds_alternative<storage::StoreError>(cancelled), "Cancellation published output");
        for (const auto& entry : std::filesystem::directory_iterator(root_.getFullPathName().toStdString()))
            require(!entry.path().filename().string().starts_with(".ayotbi-render-partial-"), "Failed/cancelled export left owned staging");
        const auto wav = full_.folder.getChildFile("mix.wav"); const auto original = wav.loadFileAsData(bytes_);
        require(original, "Cannot retain test WAV"); auto damaged = bytes_; static_cast<char*>(damaged.getData())[damaged.getSize() - 1] ^= 1;
        require(wav.replaceWithData(damaged.getData(), damaged.getSize()), "Cannot mutate test WAV");
        bool rejected = false; try { (void) render::verifyPackage(full_.folder); } catch (const std::exception&) { rejected = true; }
        require(rejected, "Changed WAV accepted"); require(wav.replaceWithData(bytes_.getData(), bytes_.getSize()), "Cannot restore test WAV");
        const auto sourceFile = full_.folder.getChildFile("source.json");
        const auto sourceText = storage::detail::readText(sourceFile.getFullPathName().toStdString());
        auto changedSource = source_; changedSource.name += " changed";
        storage::detail::atomicWrite(full_.folder.getFullPathName().toStdString(), sourceFile.getFullPathName().toStdString(), render::canonicalProject(changedSource));
        rejected = false; try { (void) render::verifyPackage(full_.folder); } catch (const std::exception&) { rejected = true; }
        require(rejected, "Changed source model accepted");
        storage::detail::atomicWrite(full_.folder.getFullPathName().toStdString(), sourceFile.getFullPathName().toStdString(), sourceText);
        const auto manifestFile = full_.folder.getChildFile("render.json");
        const auto manifest = nlohmann::json::parse(manifestFile.loadFileAsString().toStdString());
        const auto writeManifest = [&](const auto& value) {
            storage::detail::atomicWrite(full_.folder.getFullPathName().toStdString(),
                manifestFile.getFullPathName().toStdString(), value.dump(2));
        };
        const auto rejectManifest = [&](const auto& mutation, const char* message) {
            auto changed = manifest;
            mutation(changed);
            writeManifest(changed);
            bool refused = false;
            try { (void)render::verifyPackage(full_.folder); }
            catch (const std::exception&) { refused = true; }
            require(refused, message);
        };
        rejectManifest([](auto& json) { json["plugins"][0]["identity"] = "different-plugin"; }, "Changed plugin identity accepted");
        rejectManifest([](auto& json) { json["plugins"][0]["stateHash"] = std::string(64, '0'); }, "Changed plugin state hash accepted");
        rejectManifest([](auto& json) { json["outputs"][0]["peak"] = 0; }, "Changed output peak accepted");
        rejectManifest([](auto& json) { json["settings"]["bitDepth"] = 24.5; }, "Fractional render format accepted");
        rejectManifest([](auto& json) { json["sourceDocumentHash"] = "invalid"; }, "Invalid document hash accepted");
        rejectManifest([](auto& json) { json["environment"]["patch"] = "unknown"; }, "Invalid engine patch provenance accepted");
        auto legacy = manifest;
        legacy["version"] = 1;
        legacy.erase("sourceDocumentHash");
        writeManifest(legacy);
        const auto compatible = render::verifyPackage(full_.folder);
        require(compatible.source == source_ && !compatible.sourceDocumentHash, "Legacy v1 render package failed to reopen");
        writeManifest(manifest);

        const auto child = plugins::runChildProcess({ AYOTBI_PROCESS_FIXTURE }, 40);
        require(child.started && child.stopped && child.timedOut, "Child timeout not reaped");
        const auto control = plugins::runChildProcess({ AYOTBI_PROCESS_FIXTURE }, 5000, [] { return true; });
        require(control.started && control.stopped && control.cancelled && !control.timedOut, "Child cancellation not reaped");
        const auto failedControl = plugins::runChildProcess({ AYOTBI_PROCESS_FIXTURE }, 5000, {}, [] { throw std::runtime_error("control failure"); });
        require(failedControl.started && failedControl.stopped && failedControl.controlFailed && !failedControl.timedOut, "Progress failure left child running");
        project::Project plain; plain.id = "plain";
        storage::ProjectStore plainStore(root_.getChildFile("plain").getFullPathName().toStdString());
        stored(plainStore.save({ std::make_shared<const project::Project>(plain), "plain-generation", 0 }, {}));

        juce::ScopedValueSetter settingsFolder(Workspace::settingsFolder, juce::String("Ayotbi Render Workflow"));
        workspace_ = std::make_unique<Workspace>(root_.getChildFile("empty"));
        controller_ = &workspace_->controller();
        controller_->openRenderedProject(full_.folder);
    }
    bool openRecentPlainProject()
    {
        const auto menu = workspace_->getMenuForIndex(0, {});
        for (juce::PopupMenu::MenuItemIterator entry(menu); entry.next();) {
            const auto& item = entry.getItem();
            if (item.text != juce::String::fromUTF8("최근 프로젝트") || !item.isEnabled || !item.subMenu) continue;
            for (juce::PopupMenu::MenuItemIterator recent(*item.subMenu); recent.next();) {
                const auto& project = recent.getItem();
                if (project.text != "plain" || !project.isEnabled || !project.action) continue;
                project.action();
                return true;
            }
        }
        return false;
    }

    void verifyExportPanel()
    {
        const auto original = controller_->snapshot();
        require(controller_->editRouting(project::CreateBus { "delivery-test-bus", "delivery-test-out", "Reverb" }, original),
            "Cannot prepare the mixing export panel fixture");
        const juce::ScopeGuard restore { [&] { controller_->execute(project::Undo {}); } };
        auto panel = createRenderPanel(*controller_);
        juce::ComboBox* format = nullptr;
        juce::ComboBox* stems = nullptr;
        juce::ComboBox* mixingSource = nullptr;
        juce::ComboBox* mixingReturn = nullptr;
        juce::TextEditor* files = nullptr;
        for (auto* child : panel->getChildren()) {
            if (child->getTitle() == juce::String::fromUTF8("오디오 파일 포맷")) format = dynamic_cast<juce::ComboBox*>(child);
            if (child->getTitle() == juce::String::fromUTF8("트랙별 파일 선택")) stems = dynamic_cast<juce::ComboBox*>(child);
            if (child->getTitle() == juce::String::fromUTF8("원음·처리음 트랙")) mixingSource = dynamic_cast<juce::ComboBox*>(child);
            if (child->getTitle() == juce::String::fromUTF8("리턴 버스")) mixingReturn = dynamic_cast<juce::ComboBox*>(child);
            if (child->getTitle() == juce::String::fromUTF8("예정 파일과 신호")) files = dynamic_cast<juce::TextEditor*>(child);
        }
        require(format && stems && mixingSource && mixingReturn && files, "Output panel did not expose its file choices");
        format->setSelectedId(3, juce::sendNotificationSync);
        stems->setSelectedId(2, juce::sendNotificationSync);
        require(files->getText().contains("mix.flac"), "Output list omitted the selected mix format");
        for (const auto& [id, track] : controller_->snapshot().project->tracks) {
            if (track.kind != project::TrackKind::bus)
                require(files->getText().contains(juce::String("stem-" + id + ".flac")), "Output list omitted a requested stem");
        }
        stems->setSelectedId(3, juce::sendNotificationSync);
        require(mixingSource->isVisible() && mixingReturn->isVisible() && mixingSource->getNumItems() == 1
            && mixingReturn->getNumItems() == 1, "Handoff track choices are absent or have the wrong kinds");
        mixingSource->setSelectedId(1, juce::sendNotificationSync);
        mixingReturn->setSelectedId(1, juce::sendNotificationSync);
        require(files->getText().contains("dry-audio.flac") && files->getText().contains("processed-audio.flac")
            && files->getText().contains("return-delivery-test-bus.flac"), "The mixing package preview omitted an output");
        for (int width : { 466, 818, 1398 }) {
            panel->setSize(width, static_cast<int>(panel->getProperties()[width == 466 ? "detailStackedHeight" : "detailMinimumHeight"]));
            for (auto* a : panel->getChildren()) {
                if (!a->isVisible()) continue;
                require(!a->getBounds().isEmpty() && panel->getLocalBounds().contains(a->getBounds()), "Output control outside its panel");
                for (auto* b : panel->getChildren()) {
                    if (a != b && b->isVisible()) require(!a->getBounds().intersects(b->getBounds()), "Overlapping output controls");
                }
            }
        }
    }

    enum class Handoff { openMissing, saveHealthyEdit, rejectMix, rejectAffectedStem, exportHealthyStem, reopenInstalled, restored, restoredStem };

    std::string handoffPcmHash(const render::VerifiedRender& package)
    {
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(package.listeningFile().createInputStream().release(), true));
        require(reader && reader->numChannels == 2 && reader->sampleRate == 48000 && reader->lengthInSamples == 96000,
            "Handoff stem changed its channels, sample rate or duration");

        const auto frames = static_cast<int>(reader->lengthInSamples);
        std::vector<int> pcm(2 * frames);
        int* channels[] = { pcm.data(), pcm.data() + frames };
        require(reader->read(channels, 2, 0, frames, false), "Cannot decode the complete handoff stem");
        return juce::SHA256(pcm.data(), pcm.size() * sizeof(int)).toHexString().toStdString();
    }

    void beginHandoff()
    {
        storage::ProjectStore original(storage::filePath(song_));
        stored(original.pack(storage::filePath(sharedSong_), documentHash_));
        storage::ProjectStore shared(storage::filePath(sharedSong_));
        const auto saved = stored(shared.load());
        auto project = saved.project;
        project.tracks.at("b").solo = false;
        auto& plugin = project.plugins.at("gain-plugin");
        require(plugin.stateHash.has_value() && !plugin.parameters.empty(), "Saved fixture lacks a portable VST3 state");
        plugin.parameterOverrides[restoredParameter_] = restoredParameterValue_;
        auto& lane = project.automation["shared-parameter"];
        lane.target = project::AutomationTarget::pluginParameter;
        lane.targetId = "gain-plugin";
        lane.parameterId = restoredParameter_;
        lane.points.emplace("shared-point", project::AutomationPoint { {}, restoredParameterValue_ });
        expectedHandoff_ = project;
        const auto handoffSave = stored(shared.save({ std::make_shared<const project::Project>(project), "collaborator", 0 }, saved.documentHash));
        project::RenderSettings reference;
        reference.endSeconds = 2;
        reference.includeMix = false;
        reference.stems = { "a" };
        const auto originalStem = stored(render::exportProject(sharedSong_, handoffSave.documentHash, registry_, reference, root_, {}, progress_));
        restoredStemHash_ = handoffPcmHash(originalStem);
        const auto repeat = stored(render::exportProject(sharedSong_, handoffSave.documentHash, registry_, reference, root_, {}, progress_));
        baselineRepeatable_ = handoffPcmHash(repeat) == restoredStemHash_;

        session_.reset();
        engine_.reset();
        handoffController_ = std::make_unique<DesktopController>(root_.getChildFile("away"), root_.getChildFile("empty-catalogue.xml"));
        handoffController_->open(sharedSong_);
        handoff_ = Handoff::openMissing;
        deadline_ = juce::Time::getMillisecondCounterHiRes() + 35000;
    }

    void advanceHandoff()
    {
        auto& controller = *handoffController_;
        if (controller.busy() || controller.recoveryWriting()) return;
        const auto source = controller.snapshot();
        project::RenderSettings settings;
        settings.endSeconds = 2.0;
        switch (*handoff_) {
        case Handoff::openMissing:
            require(controller.folder() == sharedSong_ && *source.project == expectedHandoff_ && !controller.editingLocked()
                && controller.missingPluginInstances() == std::set<project::Id> { "gain-plugin" }, "Collaborator could not open a partially available song");
            {
                auto device = source.project->plugins.at("gain-plugin");
                device.bypassed = true;
                require(!controller.execute(project::Apply { { project::Put<project::Plugin> { "gain-plugin", device } } })
                    && *controller.snapshot().project == expectedHandoff_, "An edit replaced a missing plugin's preserved state");
            }
            require(controller.editMixer("b", { -6.0 }, source), "Independent track could not be edited");
            expectedHandoff_.tracks.at("b").gainDb = -6.0;
            require(*controller.snapshot().project == expectedHandoff_, "Independent edit changed another track");
            controller.save();
            handoff_ = Handoff::saveHealthyEdit;
            break;
        case Handoff::saveHealthyEdit: {
            storage::ProjectStore shared(storage::filePath(sharedSong_));
            const auto saved = stored(shared.load());
            require(!controller.dirty() && saved.project == expectedHandoff_
                && std::holds_alternative<std::monostate>(shared.validateContent(saved.project)), "Saving without a plugin lost its state, overrides, automation or wiring");
            controller.exportAudio(settings, root_);
            handoff_ = Handoff::rejectMix;
            break;
        }
        case Handoff::rejectMix:
            require(!controller.lastRenderFolder().isDirectory() && controller.renderStatus().contains("VST3"), "Incomplete master mix was accepted");
            settings.includeMix = false;
            settings.stems = { "bus" };
            controller.exportAudio(settings, root_);
            handoff_ = Handoff::rejectAffectedStem;
            break;
        case Handoff::rejectAffectedStem:
            require(!controller.lastRenderFolder().isDirectory() && controller.renderStatus().contains("VST3"), "Affected bus stem was accepted");
            settings.includeMix = false;
            settings.stems = { "b" };
            controller.exportAudio(settings, root_);
            handoff_ = Handoff::exportHealthyStem;
            break;
        case Handoff::exportHealthyStem: {
            const auto package = controller.lastRenderFolder();
            require(package.isDirectory(), "Independent stem export failed: " + controller.renderStatus().toStdString());
            const auto verified = render::verifyPackage(package);
            require(verified.source == expectedHandoff_ && !verified.plan.settings.includeMix && verified.plan.settings.stems == std::vector<project::Id> { "b" }
                && !package.getChildFile("mix.wav").exists() && !package.getChildFile("stem-a.wav").exists(), "Independent package included incomplete output");
            sample(package.getChildFile("stem-b.wav"), 0.25 * std::pow(10.0, -6.0 / 20.0));
            controller.openRenderedProject(package);
            handoff_ = Handoff::reopenInstalled;
            break;
        }
        case Handoff::reopenInstalled: {
            require(controller.renderListening() && controller.listeningMixFile().existsAsFile(), "Healthy stem is not available for listening");
            sample(controller.listeningMixFile(), 0.25 * std::pow(10.0, -6.0 / 20.0));
            const auto catalogue = root_.getChildFile("restored-catalogue.xml");
            stored(plugins::saveCatalogue(catalogue, { registry_.at(source_.plugins.at("gain-plugin").identifier) }));
            handoffController_.reset();
            handoffController_ = std::make_unique<DesktopController>(root_.getChildFile("studio"), catalogue);
            handoffController_->open(sharedSong_);
            handoff_ = Handoff::restored;
            break;
        }
        case Handoff::restored: {
            const auto value = controller.pluginParameterValue("gain-plugin", restoredParameter_);
            require(controller.missingPluginInstances().empty() && *source.project == expectedHandoff_ && value && std::abs(*value - restoredParameterValue_) < 0.001,
                "Reinstalled VST3 did not restore original parameter override, automation and routing");
            const auto& plugin = expectedHandoff_.plugins.at("gain-plugin");
            for (const auto& [id, captured] : plugin.parameters) {
                const auto expected = plugin.parameterOverrides.contains(id) ? plugin.parameterOverrides.at(id) : captured;
                const auto restored = controller.pluginParameterValue("gain-plugin", id);
                require(restored && std::abs(*restored - expected) < 0.001, "Opaque VST3 capture or saved override was not restored");
            }
            const auto latency = stored(controller.pluginLatencyStatus());
            require(latency.plugins.size() == 1 && latency.plugins.front().id == "gain-plugin"
                && latency.plugins.front().samples == initialLatency_, "Reported VST3 latency changed after reopening");
            if (nativeEditor_) require(controller.openPluginEditor("gain-plugin", source), "Restored VST3 native editor did not open");

            settings.includeMix = false;
            settings.stems = { "a" };
            controller.exportAudio(settings, root_);
            handoff_ = Handoff::restoredStem;
            break;
        }
        case Handoff::restoredStem: {
            const auto restored = render::verifyPackage(controller.lastRenderFolder());
            require(restored.source == expectedHandoff_, "Reinstalled plugin changed the shared source document");
            const auto hostReport = juce::String("; editor ") + (nativeEditor_ ? "opened" : "unavailable")
                + "; latency samples " + juce::String(initialLatency_);
            require(baselineRepeatable_, "Two exports of the unchanged installed project produced different PCM" + hostReport.toStdString());
            require(handoffPcmHash(restored) == restoredStemHash_, "Reinstalled plugin changed the samples of the affected stem" + hostReport.toStdString());
            stopTimer();
            completion_(true, juce::String(checks) + " missing-plugin handoff checks passed; restored stem PCM SHA-256 " + juce::String(restoredStemHash_)
                + hostReport);
            break;
        }
        }
    }

    void timerCallback() override
    {
        try {
            if (stage_ == 0) {
                ++stage_;
                if (handoffOnly_) {
                    prepare();
                    beginHandoff();
                    return;
                }
                exports();
                deadline_ = juce::Time::getMillisecondCounterHiRes() + 15000;
                return;
            }
            require(juce::Time::getMillisecondCounterHiRes() < deadline_, "Render controller workflow timed out");
            if (handoff_) { advanceHandoff(); return; }
            if (controller_->busy()) return;
            if (stage_ == 1) {
                require(controller_->renderListening() && *controller_->snapshot().project == source_ && !controller_->dirty(), "Render listening changed original model or failed activation: " + controller_->status().toStdString());
                require(controller_->listeningMixFile().existsAsFile(), "Verified listening mix missing");
                const auto projectMenu = workspace_->getMenuForIndex(0, {});
                bool openEnabled = false;
                bool saveDisabled = false;
                for (juce::PopupMenu::MenuItemIterator item(projectMenu); item.next();) {
                    const auto& entry = item.getItem();
                    const auto label = entry.text.upToFirstOccurrenceOf("\t", false, false);
                    if (label == juce::String::fromUTF8("프로젝트 열기…")) openEnabled = entry.isEnabled;
                    if (label == juce::String::fromUTF8("저장")) saveDisabled = !entry.isEnabled;
                }
                require(openEnabled && saveDisabled, "Render listening must allow opening a project while keeping save disabled");

                const auto before = controller_->snapshot(); require(!controller_->execute(project::Apply { { project::SetSettings { "changed", 960, 48000, 0 } } }), "Render listening accepted edit");
                controller_->save(); controller_->saveRecovery(); require(!controller_->recoveryWriting() && controller_->snapshot().project == before.project, "Render listening saved/captured missing plugins");
                controller_->startMidiInput("unavailable", "a", true); require(!controller_->inputActive(), "Render listening opened MIDI input");
                controller_->open(root_.getChildFile("plain")); ++stage_; return;
            }
            const auto sampleSong = root_.getChildFile("sample-timing-song");
            if (stage_ == 2) {
                if (controller_->renderListening()) {
                    require(nextLossless_ == returnedLossless_ + 1 && controller_->folder() == losslessPackages_.at(returnedLossless_)
                        && controller_->listeningMixFile().existsAsFile() && openRecentPlainProject(),
                        "Cannot return from lossless render listening through the recent project menu");
                    ++returnedLossless_;
                    return;
                }
                require(!controller_->renderListening() && controller_->snapshot().project->id == "plain",
                    "Normal open retained render mode: " + controller_->status().toStdString());
                require(nextLossless_ == returnedLossless_, "Opening the requested lossless render failed");
                if (nextLossless_ < losslessPackages_.size()) {
                    controller_->openRenderedProject(losslessPackages_[nextLossless_++]);
                    return;
                }
                require(returnedLossless_ == 2, "Missing lossless package for return-to-edit checks");
                require(controller_->renderStatus().isEmpty() && !controller_->lastRenderFolder().isDirectory(),
                    "Editing a different song retained listening status or the previous output folder");
                if (!beforeCorrupt_) {
                    beforeCorrupt_ = controller_->snapshot();
                    const auto manifest = losslessPackages_.back().getChildFile("render.json");
                    auto contents = nlohmann::json::parse(manifest.loadFileAsString().toStdString());
                    contents["outputs"][0]["sha256"] = std::string(64, '0');
                    require(manifest.replaceWithText(juce::String(contents.dump())), "Cannot alter the test render manifest");
                    controller_->openRenderedProject(losslessPackages_.back());
                    return;
                }
                require(controller_->snapshot().generation == beforeCorrupt_->generation
                    && controller_->snapshot().project == beforeCorrupt_->project && controller_->status().contains(juce::String::fromUTF8("해시")),
                    "Hash mismatch did not report failure while preserving the current editable project");
                controller_->open(sampleSong);
                ++stage_;
                return;
            }
            if (stage_ == 3) {
                verifyExportPanel();
                beforeConsolidation_ = controller_->snapshot().project;
                require(beforeConsolidation_->id == "sample-timing", "Could not open song for consolidation");
                controller_->consolidateClips({ "sample" }, [this](project::Id id) { consolidatedClip_ = std::move(id); });
                deadline_ = juce::Time::getMillisecondCounterHiRes() + 15000;
                ++stage_;
                return;
            }
            if (stage_ == 4) {
                const auto result = controller_->snapshot().project;
                require(!consolidatedClip_.empty() && result->audioClips.size() == 1 && !result->audioClips.contains("sample"),
                    "Clip consolidation failed to publish: " + controller_->status().toStdString());
                const auto& replacement = result->audioClips.at(consolidatedClip_);
                require(replacement.position == project::Ticks { 3840 } && !replacement.loop && !replacement.sourceBpm
                    && replacement.sourceLength == project::Samples { 84000 },
                    "Consolidated clip did not preserve its timeline span");
                const auto output = controller_->audioFile(replacement.assetHash);
                juce::WavAudioFormat wav;
                std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(output.createInputStream().release(), true));
                require(reader && reader->usesFloatingPointData, "Consolidation did not publish a floating-point WAV");
                sample(output, 0.25 / std::sqrt(2.0), 1.2);

                require(controller_->execute(project::Undo {}) && *controller_->snapshot().project == *beforeConsolidation_
                    && controller_->execute(project::Redo {}) && *controller_->snapshot().project == *result,
                    "Consolidation Undo/Redo did not preserve editable clips and audio");
                consolidatedProject_ = result;
                controller_->save();
                ++stage_;
                return;
            }
            if (stage_ == 5) {
                storage::ProjectStore store(sampleSong.getFullPathName().toStdString());
                require(stored(store.load()).project == *consolidatedProject_, "Saved document lost the consolidated clip");
                controller_->open(sampleSong);
                ++stage_;
                return;
            }
            if (stage_ == 6) {
                require(*controller_->snapshot().project == *consolidatedProject_, "Reopening changed the consolidated project");
                controller_->consolidateClips({ consolidatedClip_ }, [this](project::Id) { cancelledClipApplied_ = true; });
                require(controller_->busy() && !controller_->execute(project::Apply {
                    { project::SetSettings { "concurrent edit", consolidatedProject_->ticksPerQuarter,
                        consolidatedProject_->sampleRateHz, consolidatedProject_->masterGainDb } } }),
                    "Consolidation accepted a concurrent arrangement edit");
                controller_->cancelRender();
                deadline_ = juce::Time::getMillisecondCounterHiRes() + 15000;
                ++stage_;
                return;
            }
            if (stage_ == 7) {
                require(!cancelledClipApplied_ && *controller_->snapshot().project == *consolidatedProject_,
                    "Cancelled consolidation changed the project");
                controller_->scanEffect(plugin_);
                ++stage_;
                return;
            }
            if (stage_ == 8) {
                controller_->open(song_);
                deadline_ = juce::Time::getMillisecondCounterHiRes() + 30000;
                ++stage_;
                return;
            }
            if (stage_ == 9) {
                require(controller_->snapshot().project->id == source_.id, "Did not open original VST3 project for bounce");
                const auto before = controller_->snapshot();
                auto track = before.project->tracks.at("a");
                track.gainDb = -6;
                require(controller_->execute(project::Apply { { project::Put<project::Track> { "a", track, project::PutMode::replace } } }),
                    "Cannot set bounce fader");
                beforeFreeze_ = controller_->snapshot().project;
                controller_->setTrackFrozen("a", true);
                require(controller_->busy(), "Freeze did not start: " + controller_->status().toStdString());
                ++stage_;
                return;
            }
            if (stage_ == 10) {
                const auto model = controller_->snapshot().project;
                const auto& frozen = model->tracks.at("a").frozen;
                require(frozen && model->audioClips == beforeFreeze_->audioClips && model->takeGroups == beforeFreeze_->takeGroups
                    && model->tracks.at("a").pluginChain == beforeFreeze_->tracks.at("a").pluginChain,
                    "Freeze removed original content: " + controller_->status().toStdString());
                sample(controller_->audioFile(frozen->assetHash), 0.1);
                frozenProject_ = model;
                controller_->save();
                ++stage_;
                return;
            }
            if (stage_ == 11) {
                controller_->open(song_);
                ++stage_;
                return;
            }
            if (stage_ == 12) {
                require(*controller_->snapshot().project == *frozenProject_, "Saved frozen track did not reopen unchanged");
                const auto saved = stored(storage::ProjectStore(song_.getFullPathName().toStdString()).load());
                project::RenderSettings settings;
                settings.endSeconds = 2.0;
                settings.stems = { "a" };
                const auto rendered = stored(render::exportProject(song_, saved.documentHash, registry_, settings, root_, [] { return false; }, progress_));
                sample(rendered.folder.getChildFile("stem-a.wav"), 0.1 * std::pow(10.0, -6.0 / 20.0));

                controller_->setTrackFrozen("a", false);
                require(!controller_->snapshot().project->tracks.at("a").frozen
                    && controller_->snapshot().project->audioClips == beforeFreeze_->audioClips,
                    "Unfreeze did not restore original editable audio");
                require(controller_->execute(project::Undo {}) && controller_->snapshot().project->tracks.at("a").frozen
                    && controller_->execute(project::Redo {}) && !controller_->snapshot().project->tracks.at("a").frozen,
                    "Unfreeze did not support Undo and Redo");

                beforeBounce_ = controller_->snapshot();
                controller_->bounceTracks({ "a", "b" }, true, [this](project::Id id) { bouncedClip_ = std::move(id); });
                require(controller_->busy(), "Bounce did not start: " + controller_->status().toStdString());
                deadline_ = juce::Time::getMillisecondCounterHiRes() + 30000;
                ++stage_;
                return;
            }
            if (stage_ == 13) {
                const auto after = controller_->snapshot();
                require(!bouncedClip_.empty() && after.revision == beforeBounce_.revision + 1 && after.project->audioClips.size() == 2
                    && after.project->takeGroups.empty() && after.project->plugins.empty()
                    && after.project->tracks.at("a").gainDb == -6 && after.project->routes == beforeBounce_.project->routes,
                    "Group bounce lost mixer state or did not apply in one revision: " + controller_->status().toStdString());
                const auto& clip = after.project->audioClips.at(bouncedClip_);
                require(clip.trackId == "a" && clip.position == project::Ticks { 0 } && clip.sourceLength == project::Samples { 96000 },
                    "Bounced audio did not occupy the original arrangement range");
                sample(controller_->audioFile(clip.assetHash), 0.1);

                require(controller_->execute(project::Undo {}) && controller_->snapshot().project->tracks.at("a").pluginChain == std::vector<project::Id> { "gain-plugin" }
                    && controller_->snapshot().project->takeGroups == beforeBounce_.project->takeGroups
                    && controller_->snapshot().project->plugins.at("gain-plugin").stateHash.has_value(),
                    "Bounce Undo lost plugins, takes, or opaque effect state");
                require(controller_->execute(project::Redo {}) && controller_->snapshot().project == after.project,
                    "Bounce Redo lost generated audio");
                bouncedProject_ = after.project;
                controller_->save();
                ++stage_;
                return;
            }
            if (stage_ == 14) {
                controller_->open(song_);
                ++stage_;
                return;
            }
            const auto portable = root_.getChildFile("portable");
            if (stage_ == 15) {
                require(*controller_->snapshot().project == *bouncedProject_, "Saved bounce did not reopen unchanged");
                project::RenderSettings settings;
                settings.endSeconds = 2.0;
                settings.stems = { "a" };
                const auto saved = stored(storage::ProjectStore(song_.getFullPathName().toStdString()).load());
                const auto checked = stored(render::exportProject(song_, saved.documentHash, {}, settings, root_, [] { return false; }, progress_));
                sample(checked.folder.getChildFile("stem-a.wav"), 0.1 * std::pow(10.0, -6.0 / 20.0));
                controller_->packProject(portable);
                deadline_ = juce::Time::getMillisecondCounterHiRes() + 20000;
                ++stage_;
                return;
            }
            if (stage_ == 16) {
                const auto packed = stored(storage::ProjectStore(portable.getFullPathName().toStdString()).load());
                require(packed.project == *bouncedProject_ && packed.documentHash == *controller_->storedDocumentHash(),
                    "Portable project did not retain the active saved document");
                missingHash_ = packed.project.audioClips.at(bouncedClip_).assetHash;
                const auto packedAsset = portable.getChildFile("assets").getChildFile(juce::String(missingHash_) + ".wav");
                require(packedAsset.moveFileTo(root_.getChildFile("moved-original.wav")), "Cannot create missing-media fixture");
                controller_->open(portable);
                ++stage_;
                return;
            }
            if (stage_ == 17) {
                const auto& report = controller_->missingMedia();
                require(report && report->assets.size() == 1 && report->assets.front().hash == missingHash_
                    && controller_->folder() == song_, "Missing project replaced the active session or lost its report");
                controller_->relinkMissingAudio(missingHash_, root_.getChildFile("moved-original.wav"));
                ++stage_;
                return;
            }
            const auto projectTemplate = root_.getChildFile("session-template");
            const auto templateCopy = root_.getChildFile("template-copy");
            const auto templateDraft = root_.getChildFile("template-draft");
            const auto namedProject = root_.getChildFile("new-project");
            if (stage_ == 18) {
                require(!controller_->missingMedia() && controller_->folder() == portable && *controller_->snapshot().project == *bouncedProject_,
                    "Relinking did not reopen the portable project with its original arrangement");
                auto track = controller_->snapshot().project->tracks.at("a");
                track.name = "Template-only edit";
                require(controller_->execute(project::Apply { { project::Put<project::Track> { "a", track, project::PutMode::replace } } }),
                    "Cannot prepare unsaved template edit");
                controller_->saveProjectTemplate(projectTemplate, storage::ProjectIdentity { "template-copy-id", "보컬 템플릿" });
                ++stage_;
                return;
            }
            if (stage_ == 19) {
                const auto storedTemplate = stored(storage::ProjectStore(projectTemplate.getFullPathName().toStdString()).load());
                require(storedTemplate.project.id == "template-copy-id" && storedTemplate.project.name == "보컬 템플릿"
                    && storedTemplate.project.tracks.at("a").name == "Template-only edit",
                    "Template identity, name or unsaved source edit differs");
                const auto storedOriginal = stored(storage::ProjectStore(portable.getFullPathName().toStdString()).load());
                require(controller_->dirty() && storedOriginal.project == *bouncedProject_, "Template marked its source clean or changed project.json");
                require(controller_->execute(project::Undo {}), "Cannot undo the template test edit");
                controller_->save();
                ++stage_;
                return;
            }
            if (stage_ == 20) {
                controller_->createProjectFromTemplate(projectTemplate, templateCopy);
                ++stage_;
                return;
            }

            const auto live = controller_->snapshot();
            auto expected = *bouncedProject_;
            expected.id = live.project->id;
            expected.name = "보컬 템플릿";
            expected.tracks.at("a").name = "Template-only edit";
            if (stage_ == 21) {
                require(controller_->folder() == templateCopy && live.project->id != bouncedProject_->id && live.project->id != "template-copy-id"
                    && *live.project == expected && !controller_->dirty() && !controller_->canUndo(),
                    "Template did not open as an independent saved project");
                require(!templateCopy.getChildFile(".git").exists(), "Template copied Git history");
                controller_->createProjectFromTemplate(projectTemplate, templateDraft, DesktopController::TemplateOpen::draft);
                ++stage_;
                return;
            }
            if (stage_ == 22) {
                require(controller_->folder() == templateDraft && !controller_->storedDocumentHash()
                    && *live.project == expected && !controller_->canUndo(), "Template draft did not require a first save destination");
                controller_->onChooseSaveLocation = [this, namedProject](DesktopController::SaveCompletion completion) {
                    controller_->saveAs(namedProject, std::move(completion));
                };
                controller_->requestSave();
                ++stage_;
                return;
            }

            expected.name = namedProject.getFileName().toStdString();
            const auto savedProject = stored(storage::ProjectStore(namedProject.getFullPathName().toStdString()).load());
            require(controller_->folder() == namedProject && !controller_->dirty() && savedProject.project == expected,
                "First Save of a template draft did not adopt an independent named project");
            stopTimer();
            completion_(true, juce::String(checks) + " render, mixing delivery, and media recovery checks passed");
        } catch (const std::exception& error) { stopTimer(); completion_(false, juce::String::fromUTF8(error.what())); }
    }
    std::shared_ptr<const project::Project> beforeConsolidation_, consolidatedProject_;
    project::Id consolidatedClip_, bouncedClip_;
    std::string missingHash_;
    project::ProjectSnapshot beforeBounce_;
    std::shared_ptr<const project::Project> beforeFreeze_, frozenProject_, bouncedProject_;
    bool cancelledClipApplied_ = false;
    juce::File plugin_; std::function<void(bool, juce::String)> completion_;
    juce::File root_ = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("ayotbi-render-" + juce::Uuid().toString());
    juce::File song_ = root_.getChildFile("song");
    engine::PluginRegistry registry_; std::unique_ptr<te::Engine> engine_; std::unique_ptr<session::ProjectSession> session_;
    project::Project source_; std::string documentHash_; std::atomic<float> progress_ { 0 }; render::VerifiedRender full_;
    juce::MemoryBlock bytes_; std::unique_ptr<Workspace> workspace_; DesktopController* controller_ = nullptr;
    std::vector<juce::File> losslessPackages_;
    std::size_t nextLossless_ = 0, returnedLossless_ = 0;
    std::optional<project::ProjectSnapshot> beforeCorrupt_;
    juce::File sharedSong_ = root_.getChildFile("handoff-song");
    bool handoffOnly_ = false;
    std::optional<Handoff> handoff_;
    std::unique_ptr<DesktopController> handoffController_;
    project::Project expectedHandoff_;
    project::Id restoredParameter_;
    double restoredParameterValue_ = 0;
    bool nativeEditor_ = false;
    bool baselineRepeatable_ = false;
    int initialLatency_ = 0;
    std::string restoredStemHash_;
    int stage_ = 0; double deadline_ = 0;
};
}
std::unique_ptr<juce::Timer> startPluginHandoffWorkflow(juce::File plugin, std::function<void(bool, juce::String)> completion)
{
    return std::make_unique<Workflow>(plugin, std::move(completion), true);
}

std::unique_ptr<juce::Timer> startRenderWorkflow(juce::File plugin, std::function<void(bool, juce::String)> completion)
{
    return std::make_unique<Workflow>(plugin, std::move(completion));
}
}
