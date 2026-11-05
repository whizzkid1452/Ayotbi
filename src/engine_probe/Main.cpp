#include "project/Editor.h"
#include "storage/ProjectStore.h"
#include "engine/TracktionPluginStateSource.h"
#include <ayotbi/BuildInfo.h>
#include <tracktion_engine/tracktion_engine.h>

#include <cmath>
#include <future>
#include <iostream>
#include <stdexcept>

namespace ayotbi::engine_probe {
namespace te = tracktion::engine;
namespace model = ayotbi::project;
namespace storage = ayotbi::storage;
using tracktion::TimePosition;
using tracktion::TimeDuration;

void require(bool condition, const std::string& message)
{
    if (!condition) throw std::runtime_error(message);
}
template <typename T>
T stored(storage::StoreResult<T> result)
{
    if (const auto* error = std::get_if<storage::StoreError>(&result)) throw std::runtime_error(error->code + ": " + error->message);
    return std::get<T>(std::move(result));
}
class IsolatedStorage final : public te::PropertyStorage {
public:
    explicit IsolatedStorage(juce::File folder) : PropertyStorage("AyotbiEngineProbe"), root(std::move(folder)) {}
    juce::File getAppCacheFolder() override { return root; }
    juce::File getAppPrefsFolder() override { return root; }
private:
    juce::File root;
};
class Behaviour final : public te::EngineBehaviour {
public:
    bool autoInitialiseDeviceManager() override { return false; }
    bool shouldOpenAudioInputByDefault() override { return false; }
};

// Deliberately small P04 experiment. Unsupported model features are rejected.
std::unique_ptr<te::Edit> executionEdit(te::Engine& engine, const model::ProjectSnapshot& snapshot,
    const storage::ProjectStore& store, const std::map<std::string, juce::PluginDescription>& registry)
{
    const auto& project = *snapshot.project;
    require(model::validateProject(project).empty(), "Invalid source model");
    require(!project.tracks.empty() && project.tracks.size() <= 16 && project.tempoMap.size() == 1
        && project.timeSignatures.size() == 1 && project.timeSignatures[0].numerator == 4
        && project.timeSignatures[0].denominator == 4 && project.midiClips.empty()
        && project.patterns.empty() && project.automation.empty(), "Prototype supports audio tracks and constant 4/4 time only");
    const auto checkGain = [](double value) { require(value >= -60 && value <= 6, "Prototype gain range is -60 to +6 dB"); };
    checkGain(project.masterGainDb);
    for (const auto& [id, track] : project.tracks) {
        (void)id; require(track.kind == model::TrackKind::audio, "Prototype does not support bus or MIDI tracks"); checkGain(track.gainDb);
    }
    for (const auto& [id, route] : project.routes) {
        (void)id;
        require(route.kind == model::RouteKind::output && !route.destinationTrackId && route.gainDb == 0.0,
                "Prototype routes must go directly to master at unity gain");
    }
    auto edit = te::Edit::createSingleTrackEdit(engine);
    edit->ensureNumberOfAudioTracks(static_cast<int>(project.tracks.size()));
    edit->tempoSequence.getTempo(0)->setBpm(project.tempoMap[0].bpm);
    edit->getMasterVolumePlugin()->setVolumeDb(static_cast<float>(project.masterGainDb));
    edit->state.setProperty("ayotbiProjectId", juce::String(project.id), nullptr);
    edit->state.setProperty("ayotbiGeneration", juce::String(snapshot.generation), nullptr);
    edit->state.setProperty("ayotbiRevision", static_cast<juce::int64>(snapshot.revision), nullptr);
    std::map<model::Id, te::AudioTrack*> tracks;
    const auto engineTracks = te::getAudioTracks(*edit);
    for (std::size_t i = 0; i < project.trackOrder.size(); ++i) {
        const auto& id = project.trackOrder[i];
        const auto& source = project.tracks.at(id);
        auto* target = engineTracks[static_cast<int>(i)];
        tracks.emplace(id, target);
        target->setName(juce::String(source.name));
        target->state.setProperty("ayotbiId", juce::String(id), nullptr);
        target->setMute(source.muted); target->setSolo(source.solo);
        target->getVolumePlugin()->setVolumeDb(static_cast<float>(source.gainDb));
        target->getVolumePlugin()->setPan(static_cast<float>(source.pan));
        int index = 0;
        for (const auto& pluginId : source.pluginChain) {
            const auto& plugin = project.plugins.at(pluginId);
            const auto description = registry.find(plugin.identifier);
            require(description != registry.end(), "Plugin is absent from the explicit registry");
            require(plugin.format == model::PluginFormat::vst3 && description->second.pluginFormatName == "VST3",
                    "Prototype supports an explicitly registered VST3 only");
            auto created = edit->getPluginCache().createNewPlugin(te::ExternalPlugin::xmlTypeName, description->second);
            auto* external = dynamic_cast<te::ExternalPlugin*>(created.get());
            require(external != nullptr, "Cannot create external plugin");
            target->pluginList.insertPlugin(created, index++, nullptr);
            external->initialiseFully();
            auto* processor = external->getAudioPluginInstance();
            require(processor != nullptr && external->getLoadError().isEmpty(), "External plugin failed to initialise");
            external->state.setProperty("ayotbiId", juce::String(pluginId), nullptr);
            if (plugin.stateHash) {
                const auto file = juce::File(store.contentPath(storage::ContentKind::pluginState, *plugin.stateHash).string());
                juce::MemoryBlock state;
                require(file.getSize() <= 64 * 1024 * 1024 && file.loadFileAsData(state), "Cannot read plugin state");
                processor->setStateInformation(state.getData(), static_cast<int>(state.getSize()));
            } else {
                for (const auto& [id, setting] : plugin.parameters) {
                    juce::HostedAudioProcessorParameter* found = nullptr;
                    for (int p = 0; p < processor->getParameters().size(); ++p)
                        if (processor->getHostedParameter(p)->getParameterID().toStdString() == id) found = processor->getHostedParameter(p);
                    require(found != nullptr, "Plugin parameter is unavailable");
                    found->setValueNotifyingHost(static_cast<float>(setting));
                }
            }
            external->flushPluginStateToValueTree();
        }
    }
    for (const auto& [id, clip] : project.audioClips) {
        const auto& asset = project.assets.at(clip.assetHash);
        const double start = static_cast<double>(clip.position.value) / project.ticksPerQuarter * 60.0 / project.tempoMap[0].bpm;
        const double length = static_cast<double>(clip.sourceLength.value) / asset.sampleRateHz;
        const double offset = static_cast<double>(clip.sourceOffset.value) / asset.sampleRateHz;
        require(std::isfinite(start + length + offset) && start + length + offset <= 86400, "Prototype range must fit within one day");
        checkGain(clip.gainDb);
        te::ClipPosition position { { TimePosition::fromSeconds(start), TimePosition::fromSeconds(start + length) }, TimeDuration::fromSeconds(offset) };
        auto target = tracks.at(clip.trackId)->insertWaveClip(juce::String(id),
            juce::File(store.contentPath(storage::ContentKind::audio, clip.assetHash).string()), position, false);
        require(target != nullptr, "Cannot create engine audio clip");
        target->state.setProperty("ayotbiId", juce::String(id), nullptr);
        target->setUsesProxy(false); target->setAutoTempo(false);
        target->setGainDB(static_cast<float>(clip.gainDb));
        target->setFadeIn(TimeDuration::fromSeconds(static_cast<double>(clip.fadeIn.value) / asset.sampleRateHz));
        target->setFadeOut(TimeDuration::fromSeconds(static_cast<double>(clip.fadeOut.value) / asset.sampleRateHz));
    }
    edit->getUndoManager().clearUndoHistory();
    return edit;
}

juce::AudioBuffer<float> render(te::Edit& edit, const juce::File& output)
{
    te::Renderer::Parameters params(edit);
    params.destFile = output;
    params.audioFormat = edit.engine.getAudioFileFormatManager().getWavFormat();
    params.bitDepth = 24; params.sampleRateForAudio = 48000; params.blockSizeForAudio = 128;
    params.time = { TimePosition::fromSeconds(0), TimePosition::fromSeconds(2) };
    params.tracksToDo = te::toBitSet(te::getAllTracks(edit));
    params.usePlugins = true; params.useMasterPlugins = true; params.canRenderInMono = false;
    te::Edit::ScopedRenderStatus rendering(edit, true);
    te::Renderer::RenderTask task("Ayotbi model validation", params, nullptr, nullptr);
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 15000;
    while (task.runJob() == juce::ThreadPoolJob::jobNeedsRunningAgain) {
        require(task.errorMessage.isEmpty(), task.errorMessage.toStdString());
        require(juce::Time::getMillisecondCounterHiRes() < deadline, "Offline render deadline exceeded");
        juce::Thread::sleep(1);
    }
    require(task.errorMessage.isEmpty() && output.existsAsFile(), "Render did not create a valid output file");
    juce::WavAudioFormat wav;
    auto stream = output.createInputStream();
    require(stream != nullptr, "Cannot read rendered WAV");
    std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(stream.release(), true));
    require(reader && reader->sampleRate == 48000 && reader->lengthInSamples == 96000 && reader->numChannels == 2,
            "Rendered WAV must be 2 seconds, 48kHz stereo");
    juce::AudioBuffer<float> audio(2, 96000);
    require(reader->read(&audio, 0, 96000, 0, true, true), "Cannot decode rendered WAV");
    for (int channel = 0; channel < 2; ++channel)
        for (int sample = 0; sample < 96000; ++sample) require(std::isfinite(audio.getSample(channel, sample)), "Non-finite rendered sample");
    return audio;
}

void createSource(const juce::File& path)
{
    juce::WavAudioFormat wav;
    auto output = path.createOutputStream();
    require(output != nullptr, "Cannot create synthetic source WAV");
    std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(output.release(), 48000, 2, 24, {}, 0));
    require(writer != nullptr, "Cannot create WAV writer");
    juce::AudioBuffer<float> audio(2, 48000);
    for (int sample = 0; sample < 48000; ++sample) {
        const float value = 0.25f * std::sin(2.0f * juce::MathConstants<float>::pi * 440.0f * sample / 48000.0f);
        for (int channel = 0; channel < 2; ++channel) audio.setSample(channel, sample, value);
    }
    require(writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples()), "Cannot finish source WAV");
}

class Application final : public juce::JUCEApplication {
public:
    const juce::String getApplicationName() override { return "Ayotbi Engine Probe"; }
    const juce::String getApplicationVersion() override { return juce::String(build::version.data()); }
    bool moreThanOneInstanceAllowed() override { return true; }
    void initialise(const juce::String& commandLine) override
    {
        auto args = juce::StringArray::fromTokens(commandLine, true);
        for (auto& arg : args) arg = arg.unquoted();
        if (args.size() != 3 || args[0] != "--self-test" || args[1] != "--plugin") { fail("Use --self-test --plugin <test-gain-vst3-bundle>", 2); return; }
        try { run(args[2]); } catch (const std::exception& e) { fail(e.what(), 1); }
        quit();
    }
    void shutdown() override { engine.reset(); if (scratch.isDirectory()) scratch.deleteRecursively(); }
private:
    juce::File scratch;
    std::unique_ptr<te::Engine> engine;
    void fail(const juce::String& error, int code)
    {
        auto report = juce::DynamicObject::Ptr(new juce::DynamicObject());
        report->setProperty("status", "failed"); report->setProperty("error", error);
        std::cout << juce::JSON::toString(juce::var(report.get())).toStdString() << '\n'; setApplicationReturnValue(code); quit();
    }
    void run(const juce::String& pluginPath)
    {
        scratch = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("ayotbi-engine-" + juce::Uuid().toString());
        require(scratch.createDirectory().wasOk(), "Cannot create engine probe directory");
        engine = std::make_unique<te::Engine>(std::make_unique<IsolatedStorage>(scratch.getChildFile("engine")), nullptr, std::make_unique<Behaviour>());
        require(engine->getDeviceManager().deviceManager.getCurrentAudioDevice() == nullptr, "Probe must not open an audio device");
        const auto source = scratch.getChildFile("source.wav"); createSource(source);
        storage::ProjectStore store(scratch.getChildFile("song").getFullPathName().toStdString());
        const auto hash = stored(store.importContent(storage::ContentKind::audio, source.getFullPathName().toStdString()));
        model::Project project; project.id = "engine-proof"; project.name = "엔진 연결 검증";
        model::Editor editor(project, "activation-a");
        const auto apply = [&](const char* id, model::EditAction action) {
            const auto result = editor.execute({ id, "activation-a", editor.snapshot().revision, std::move(action), 1 });
            require(result.accepted, "Core edit failed");
        };
        apply("register-source", model::Apply { { model::Put<model::Track> { "audio", model::Track { "보컬" } },
            model::SetTrackOrder { { "audio" } }, model::Put<model::Route> { "out", model::Route { "audio" } },
            model::Put<model::AudioAsset> { hash, model::AudioAsset { 48000, 2, { 48000 } } },
            model::Put<model::AudioClip> { "clip", model::AudioClip { "audio", hash, { 960 }, { 0 }, { 48000 } } } } });
        const auto baselineSnapshot = editor.snapshot();
        auto initial = executionEdit(*engine, baselineSnapshot, store, {});
        auto baseline = render(*initial, scratch.getChildFile("baseline.wav")); initial.reset();
        const auto baselinePeak = baseline.getMagnitude(30000, 24000);
        require(baselinePeak > 0.1 && baseline.getMagnitude(0, 20000) < 0.00001, "Tick position did not produce initial silence and expected audio");
        auto track = editor.snapshot().project->tracks.at("audio"); track.gainDb = -6;
        apply("gain", model::Apply { { model::Put<model::Track> { "audio", track, model::PutMode::replace } } });
        auto quieter = executionEdit(*engine, editor.snapshot(), store, {});
        const auto quiet = render(*quieter, scratch.getChildFile("quiet.wav")); quieter.reset();
        const auto ratio = quiet.getMagnitude(30000, 24000) / baselinePeak;
        require(std::abs(ratio - std::pow(10.0, -6.0 / 20)) < 0.002, "Core gain change did not reach engine output");
        apply("undo-gain", model::Undo {});
        auto undone = executionEdit(*engine, editor.snapshot(), store, {});
        const auto restored = render(*undone, scratch.getChildFile("undo.wav")); undone.reset();
        double undoDifference = 0;
        for (int c = 0; c < 2; ++c) for (int i = 0; i < 96000; ++i)
            undoDifference = std::max(undoDifference, std::abs(static_cast<double>(baseline.getSample(c, i) - restored.getSample(c, i))));
        require(undoDifference < 0.00001, "Core undo did not restore the original rendered samples");

        auto& manager = engine->getPluginManager();
        juce::OwnedArray<juce::PluginDescription> descriptions;
        for (auto* format : manager.pluginFormatManager.getFormats()) if (format->getName() == "VST3") format->findAllTypesForFile(descriptions, pluginPath);
        require(descriptions.size() == 1 && descriptions[0]->name == "Ayotbi Test Gain", "Expected the controlled test VST3 fixture");
        const auto description = *descriptions[0]; manager.knownPluginList.addType(description);
        juce::String error;
        auto probe = manager.pluginFormatManager.createPluginInstance(description, 48000, 128, error);
        require(probe && !probe->getParameters().isEmpty(), "Cannot discover test plugin parameter");
        const auto parameterId = probe->getHostedParameter(0)->getParameterID().toStdString(); probe.reset();
        const auto identifier = te::createIdentifierString(description).toStdString();
        const std::map<std::string, juce::PluginDescription> registry { { identifier, description } };
        model::Plugin plugin { model::PluginFormat::vst3, identifier, std::nullopt, { { parameterId, 0.25 } } };
        track = editor.snapshot().project->tracks.at("audio"); track.pluginChain = { "gain-fx" };
        apply("add-plugin", model::Apply { { model::Put<model::Plugin> { "gain-fx", plugin }, model::Put<model::Track> { "audio", track, model::PutMode::replace } } });
        auto effected = executionEdit(*engine, editor.snapshot(), store, registry);
        const auto wet = render(*effected, scratch.getChildFile("plugin.wav"));
        const auto pluginRatio = wet.getMagnitude(30000, 24000) / baselinePeak;
        require(std::abs(pluginRatio - 0.25) < 0.002, "Core plugin parameter did not reach Tracktion render");
        const auto beforeSave = editor.snapshot();
        const auto undoBeforeSave = editor.canUndo();
        const auto redoBeforeSave = editor.canRedo();
        ayotbi::engine::TracktionPluginStateSource stateSource(*effected);
        const auto captured = stored(storage::captureProjectSnapshot(editor, stateSource));
        const auto saved = stored(std::async(std::launch::async, [&store, captured, beforeSave] {
            return storage::saveProjectSnapshot(captured, beforeSave, store, std::nullopt);
        }).get());
        auto loaded = stored(store.load()); effected.reset();
        require(loaded.documentHash == saved.documentHash, "Saved model hash changed on load");
        require(saved.matches(editor.snapshot()) && editor.snapshot().project == beforeSave.project
            && editor.snapshot().revision == beforeSave.revision && editor.canUndo() == undoBeforeSave
            && editor.canRedo() == redoBeforeSave, "Saving plugin snapshots changed the editor or Undo");
        require(loaded.project.plugins.at("gain-fx").stateHash.has_value(), "Snapshot did not persist complete plugin state");
        // Reopening an older document may contain a stale cache; the full state wins.
        loaded.project.plugins.at("gain-fx").parameters[parameterId] = 0.75;
        model::Editor reopened(loaded.project, "activation-b");
        auto reloaded = executionEdit(*engine, reopened.snapshot(), store, registry);
        const auto reloadedAudio = render(*reloaded, scratch.getChildFile("reloaded.wav")); reloaded.reset();
        const auto reloadedRatio = reloadedAudio.getMagnitude(30000, 24000) / baselinePeak;
        require(std::abs(reloadedRatio - 0.25) < 0.002, "Stale parameter cache overwrote full plugin state");
        require(engine->getDeviceManager().deviceManager.getCurrentAudioDevice() == nullptr, "Offline render opened an audio device");
        auto report = juce::DynamicObject::Ptr(new juce::DynamicObject());
        report->setProperty("status", "passed"); report->setProperty("deviceOpened", false);
        report->setProperty("baselinePeak", baselinePeak); report->setProperty("gainRatio", ratio);
        report->setProperty("undoMaximumSampleDifference", undoDifference); report->setProperty("pluginRatio", pluginRatio);
        report->setProperty("reloadedPluginRatio", reloadedRatio); report->setProperty("savedRevision", static_cast<juce::int64>(editor.snapshot().revision));
        report->setProperty("snapshotPreservedHistory", true);
        report->setProperty("sourceKind", "syntheticWav"); report->setProperty("sampleRateHz", 48000); report->setProperty("renderSamples", 96000);
        std::cout << juce::JSON::toString(juce::var(report.get())).toStdString() << '\n';
    }
};
}
START_JUCE_APPLICATION(ayotbi::engine_probe::Application)
