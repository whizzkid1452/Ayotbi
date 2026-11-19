#include "project/Editor.h"
#include "storage/ProjectStore.h"
#include "engine/TracktionProjectRuntime.h"
#include "engine/ProjectEngineBehaviour.h"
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
class Behaviour final : public ayotbi::engine::ProjectEngineBehaviour {
public:
    bool autoInitialiseDeviceManager() override { return false; }
    bool shouldOpenAudioInputByDefault() override { return false; }
};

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
    std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(output.release(), 44100, 2, 24, {}, 0));
    require(writer != nullptr, "Cannot create WAV writer");
    juce::AudioBuffer<float> audio(2, 44100);
    for (int sample = 0; sample < 44100; ++sample) {
        const float value = 0.25f * std::sin(2.0f * juce::MathConstants<float>::pi * 440.0f * sample / 44100.0f);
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
        ayotbi::engine::PluginRegistry registry;
        ayotbi::session::ProjectSession projectSession(project, "activation-a", [&](const model::ProjectSnapshot& snapshot)
            -> storage::StoreResult<std::unique_ptr<ayotbi::session::ProjectRuntime>> {
            return std::unique_ptr<ayotbi::session::ProjectRuntime>(
                std::make_unique<ayotbi::engine::TracktionProjectRuntime>(*engine, snapshot, store, registry));
        });
        const auto currentEdit = [&]() -> te::Edit& {
            return dynamic_cast<ayotbi::engine::TracktionProjectRuntime&>(projectSession.runtime()).edit();
        };
        const auto apply = [&](const char* id, model::EditAction action) {
            const auto before = projectSession.editor().snapshot();
            const auto result = projectSession.execute({ id, before.generation, before.revision, std::move(action), 1 });
            require(result.accepted, "Core edit failed");
        };
        apply("register-source", model::Apply { { model::Put<model::Track> { "audio", model::Track { "보컬" } },
            model::SetTrackOrder { { "audio" } }, model::Put<model::Route> { "out", model::Route { "audio" } },
            model::Put<model::AudioAsset> { hash, model::AudioAsset { 44100, 2, { 44100 } } },
            model::Put<model::AudioClip> { "clip", model::AudioClip { "audio", hash, { 960 }, { 0 }, { 44100 } } } } });
        auto baseline = render(currentEdit(), scratch.getChildFile("baseline.wav"));
        const auto baselinePeak = baseline.getMagnitude(30000, 24000);
        require(baselinePeak > 0.1 && baseline.getMagnitude(0, 20000) < 0.00001, "Tick position did not produce initial silence and expected audio");
        auto track = projectSession.editor().snapshot().project->tracks.at("audio"); track.gainDb = -6;
        apply("gain", model::Apply { { model::Put<model::Track> { "audio", track, model::PutMode::replace } } });
        const auto quiet = render(currentEdit(), scratch.getChildFile("quiet.wav"));
        const auto ratio = quiet.getMagnitude(30000, 24000) / baselinePeak;
        require(std::abs(ratio - std::pow(10.0, -6.0 / 20)) < 0.002, "Core gain change did not reach engine output");
        apply("undo-gain", model::Undo {});
        const auto restored = render(currentEdit(), scratch.getChildFile("undo.wav"));
        double undoDifference = 0;
        for (int c = 0; c < 2; ++c) for (int i = 0; i < 96000; ++i)
            undoDifference = std::max(undoDifference, std::abs(static_cast<double>(baseline.getSample(c, i) - restored.getSample(c, i))));
        require(undoDifference < 0.00001, "Core undo did not restore the original rendered samples");

        auto fadedClip = projectSession.editor().snapshot().project->audioClips.at("clip");
        fadedClip.fadeIn.value = 22050; fadedClip.fadeOut.value = 22050;
        apply("clip-fades", model::Apply { { model::Put<model::AudioClip> { "clip", fadedClip, model::PutMode::replace } } });
        const auto faded = render(currentEdit(), scratch.getChildFile("fades.wav"));
        const auto fadeInRatio = faded.getRMSLevel(0, 24000, 2400) / baseline.getRMSLevel(0, 24000, 2400);
        const auto fadeOutRatio = faded.getRMSLevel(0, 69600, 2400) / baseline.getRMSLevel(0, 69600, 2400);
        require(fadeInRatio < 0.4 && fadeOutRatio < 0.4, "Clip fades did not reach engine output");
        apply("undo-fades", model::Undo {});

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
        registry.emplace(identifier, description);
        model::Plugin plugin { model::PluginFormat::vst3, identifier, std::nullopt, { { parameterId, 0.25 } } };
        track = projectSession.editor().snapshot().project->tracks.at("audio"); track.pluginChain = { "gain-fx" };
        apply("add-plugin", model::Apply { { model::Put<model::Plugin> { "gain-fx", plugin }, model::Put<model::Track> { "audio", track, model::PutMode::replace } } });
        const auto wet = render(currentEdit(), scratch.getChildFile("plugin.wav"));
        const auto pluginRatio = wet.getMagnitude(30000, 24000) / baselinePeak;
        require(std::abs(pluginRatio - 0.25) < 0.002, "Core plugin parameter did not reach Tracktion render");
        const auto beforeSave = projectSession.editor().snapshot();
        const auto undoBeforeSave = projectSession.editor().canUndo();
        const auto redoBeforeSave = projectSession.editor().canRedo();
        const auto captured = stored(storage::captureProjectSnapshot(projectSession.editor(), projectSession.runtime().pluginSnapshots()));
        const auto saved = stored(std::async(std::launch::async, [&store, captured, beforeSave] {
            return storage::saveProjectSnapshot(captured, beforeSave, store, std::nullopt);
        }).get());
        auto loaded = stored(store.load());
        require(loaded.documentHash == saved.documentHash, "Saved model hash changed on load");
        require(saved.matches(projectSession.editor().snapshot()) && projectSession.editor().snapshot().project == beforeSave.project
            && projectSession.editor().snapshot().revision == beforeSave.revision && projectSession.editor().canUndo() == undoBeforeSave
            && projectSession.editor().canRedo() == redoBeforeSave, "Saving plugin snapshots changed the editor or Undo");
        require(loaded.project.plugins.at("gain-fx").stateHash.has_value(), "Snapshot did not persist complete plugin state");
        // Reopening an older document may contain a stale cache; the full state wins.
        loaded.project.plugins.at("gain-fx").parameters[parameterId] = 0.75;
        stored(projectSession.open(loaded.project, "activation-b"));
        const auto reloadedAudio = render(currentEdit(), scratch.getChildFile("reloaded.wav"));
        const auto reloadedRatio = reloadedAudio.getMagnitude(30000, 24000) / baselinePeak;
        require(std::abs(reloadedRatio - 0.25) < 0.002, "Stale parameter cache overwrote full plugin state");

        auto edited = loaded.project.plugins.at("gain-fx");
        edited.parameterOverrides[parameterId] = 0.5;
        const auto* beforeParameterEdit = &projectSession.runtime();
        apply("change-plugin-parameter", model::Apply { { model::Put<model::Plugin> { "gain-fx", edited, model::PutMode::replace } } });
        require(&projectSession.runtime() == beforeParameterEdit, "A parameter edit replaced the plug-in instance");
        const auto changed = projectSession.editor().snapshot();
        auto invalid = edited;
        invalid.parameterOverrides["missing-parameter"] = 0.5;
        const auto rejected = projectSession.execute({ "missing-plugin-parameter", changed.generation, changed.revision,
            model::Apply { { model::Put<model::Plugin> { "gain-fx", invalid, model::PutMode::replace } } } });
        require(!rejected.accepted && projectSession.editor().snapshot().project == changed.project,
            "Unavailable parameter was partially accepted");

        const auto changedAudio = render(currentEdit(), scratch.getChildFile("changed.wav"));
        const auto changedRatio = changedAudio.getMagnitude(30000, 24000) / baselinePeak;
        require(std::abs(changedRatio - 0.5) < 0.002, "Explicit parameter edit did not reach the existing plug-in");
        const auto updatedState = stored(storage::captureProjectSnapshot(projectSession.editor(), projectSession.runtime().pluginSnapshots()));
        const auto materialised = stored(storage::materialiseProjectSnapshot(updatedState, changed, store));
        require(materialised.project->plugins.at("gain-fx").parameterOverrides.empty()
            && materialised.project->plugins.at("gain-fx").stateHash != edited.stateHash,
            "A new plug-in snapshot retained a redundant parameter override");

        apply("undo-plugin-parameter", model::Undo {});
        const auto undone = render(currentEdit(), scratch.getChildFile("undone-plugin.wav"));
        require(std::abs(undone.getMagnitude(30000, 24000) / baselinePeak - 0.25) < 0.002,
            "Undo used the stale cache instead of restoring the original state");
        apply("redo-plugin-parameter", model::Redo {});
        const auto redone = render(currentEdit(), scratch.getChildFile("redone-plugin.wav"));
        require(std::abs(redone.getMagnitude(30000, 24000) / baselinePeak - 0.5) < 0.002, "Redo did not restore the explicit edit");

        const auto document = stored(store.save(changed, saved.documentHash));
        const auto reopened = stored(store.load());
        require(reopened.documentHash == document.documentHash && reopened.project.plugins.at("gain-fx") == edited,
            "Plugin parameter override did not round-trip through storage");
        stored(projectSession.open(reopened.project, "activation-c"));
        const auto reopenedAudio = render(currentEdit(), scratch.getChildFile("override-reopened.wav"));
        require(std::abs(reopenedAudio.getMagnitude(30000, 24000) / baselinePeak - 0.5) < 0.002,
            "Reopen did not restore the explicit edit over the state blob");
        require(engine->getDeviceManager().deviceManager.getCurrentAudioDevice() == nullptr, "Offline render opened an audio device");
        auto report = juce::DynamicObject::Ptr(new juce::DynamicObject());
        report->setProperty("status", "passed"); report->setProperty("deviceOpened", false);
        report->setProperty("baselinePeak", baselinePeak); report->setProperty("gainRatio", ratio);
        report->setProperty("undoMaximumSampleDifference", undoDifference); report->setProperty("pluginRatio", pluginRatio);
        report->setProperty("editedPluginRatio", changedRatio);
        report->setProperty("reloadedPluginRatio", reloadedRatio); report->setProperty("savedRevision", static_cast<juce::int64>(beforeSave.revision));
        report->setProperty("snapshotPreservedHistory", true);
        report->setProperty("sourceKind", "syntheticWav"); report->setProperty("sourceSampleRateHz", 44100);
        report->setProperty("sampleRateHz", 48000); report->setProperty("renderSamples", 96000);
        report->setProperty("fadeInRmsRatio", fadeInRatio); report->setProperty("fadeOutRmsRatio", fadeOutRatio);
        std::cout << juce::JSON::toString(juce::var(report.get())).toStdString() << '\n';
    }
};
}
START_JUCE_APPLICATION(ayotbi::engine_probe::Application)
