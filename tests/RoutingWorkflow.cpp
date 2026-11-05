#include "RoutingWorkflow.h"
#include "engine/TracktionProjectRuntime.h"
#include <cmath>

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
    explicit Properties(juce::File folder) : PropertyStorage("AyotbiRoutingTest"), folder_(std::move(folder)) {}
    juce::File getAppCacheFolder() override { return folder_; }
    juce::File getAppPrefsFolder() override { return folder_; }
private:
    juce::File folder_;
};
class RoutingWorkflow final : public juce::Timer {
public:
    explicit RoutingWorkflow(std::function<void(bool, juce::String)> completion) : completion_(std::move(completion)) { startTimer(1); }
    ~RoutingWorkflow() override { stopTimer(); session_.reset(); engine_.reset(); folder_.deleteRecursively(); }
private:
    engine::TracktionProjectRuntime& runtime() { return dynamic_cast<engine::TracktionProjectRuntime&>(session_->runtime()); }
    void apply(project::EditAction action)
    {
        const auto source = session_->editor().snapshot();
        const auto result = session_->execute({ "edit-" + std::to_string(++requests_), source.generation, source.revision, std::move(action) });
        require(result.accepted, result.errors.empty() ? "Routing edit failed" : result.errors.front().message);
    }
    void plan(project::RoutingEdit edit)
    {
        auto planned = project::planRoutingEdit(*session_->editor().snapshot().project, edit);
        require(std::holds_alternative<project::Apply>(planned), "Routing plan failed"); apply(std::get<project::Apply>(std::move(planned)));
    }
    void track(const char* id, double gain, bool mute = false, bool solo = false)
    {
        auto value = session_->editor().snapshot().project->tracks.at(id); value.gainDb = gain; value.muted = mute; value.solo = solo;
        apply(project::Apply { { project::Put<project::Track> { id, value, project::PutMode::replace } } });
    }
    void output(double expected)
    {
        const auto file = folder_.getChildFile("render-" + juce::String(++renders_) + ".wav"); auto& edit = runtime().edit();
        te::Renderer::Parameters parameters(edit); parameters.destFile = file;
        parameters.audioFormat = edit.engine.getAudioFileFormatManager().getWavFormat(); parameters.bitDepth = 24;
        parameters.sampleRateForAudio = 48000; parameters.blockSizeForAudio = 128;
        parameters.time = { tracktion::TimePosition::fromSeconds(0), tracktion::TimePosition::fromSeconds(1) };
        parameters.tracksToDo = te::toBitSet(te::getAllTracks(edit)); parameters.usePlugins = true; parameters.useMasterPlugins = true; parameters.canRenderInMono = false;
        {
            te::Edit::ScopedRenderStatus rendering(edit, true); te::Renderer::RenderTask task("Routing validation", parameters, nullptr, nullptr);
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 10000;
            while (task.runJob() == juce::ThreadPoolJob::jobNeedsRunningAgain) {
                require(task.errorMessage.isEmpty() && juce::Time::getMillisecondCounterHiRes() < deadline, "Routing render failed or timed out");
            }
            require(task.errorMessage.isEmpty() && file.existsAsFile(), "Routing render did not finish");
        }
        juce::WavAudioFormat wav; std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(file.createInputStream().release(), true));
        require(reader && reader->sampleRate == 48000 && reader->lengthInSamples == 48000 && reader->numChannels == 2, "Routing WAV metadata differs");
        juce::AudioBuffer<float> audio(2, 48000); require(reader->read(&audio, 0, 48000, 0, true, true), "Cannot decode routing WAV");
        for (int channel = 0; channel < 2; ++channel) for (int sample = 24000; sample < 36000; ++sample)
            require(std::isfinite(audio.getSample(channel, sample)) && std::abs(audio.getSample(channel, sample) - expected) < 0.001,
                "Routing render " + std::to_string(renders_) + " differs: expected " + std::to_string(expected) + " got " + std::to_string(audio.getSample(channel, sample)));
        require(engine_->getDeviceManager().deviceManager.getCurrentAudioDevice() == nullptr, "Routing test opened a real audio device");
    }
    void prepare()
    {
        require(folder_.createDirectory().wasOk(), "Cannot create routing test folder");
        engine_ = std::make_unique<te::Engine>(std::make_unique<Properties>(folder_.getChildFile("engine")), nullptr, std::make_unique<Behaviour>());
        const auto file = folder_.getChildFile("dc.wav"); juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(file.createOutputStream().release(), 48000, 2, 24, {}, 0));
        require(writer != nullptr, "Cannot write routing source"); juce::AudioBuffer<float> audio(2, 96000);
        for (int channel = 0; channel < 2; ++channel) juce::FloatVectorOperations::fill(audio.getWritePointer(channel), 0.25f, 96000);
        require(writer->writeFromAudioSampleBuffer(audio, 0, 96000), "Cannot finish routing source"); writer.reset();
        const auto hash = stored(store_.importContent(storage::ContentKind::audio, file.getFullPathName().toStdString()));
        project::Project model; model.id = "routing";
        model.assets.emplace(hash, project::AudioAsset { 48000, 2, { 96000 } });
        for (const auto* id : { "a", "b", "bus", "fx" }) {
            project::Track value; value.name = id; if (std::string(id) == "bus" || std::string(id) == "fx") value.kind = project::TrackKind::bus;
            model.tracks.emplace(id, value); model.trackOrder.push_back(id); model.routes.emplace(std::string(id) + "-out", project::Route { id });
        }
        for (const auto* id : { "a", "b" }) model.audioClips.emplace(std::string(id) + "-clip", project::AudioClip { id, hash, {}, {}, { 96000 } });
        model.routes.at("a-out").destinationTrackId = "bus"; model.routes.at("a-out").gainDb = -6;
        model.routes.emplace("a-fx", project::Route { "a", "fx", project::RouteKind::send, -6, true }); original_ = model;
        session_ = std::make_unique<session::ProjectSession>(model, "routing-generation", [this](const project::ProjectSnapshot& source)
            -> storage::StoreResult<std::unique_ptr<session::ProjectRuntime>> {
            ++preparations_; return std::unique_ptr<session::ProjectRuntime>(std::make_unique<engine::TracktionProjectRuntime>(*engine_, source, store_, engine::PluginRegistry {}));
        });
    }
    void run()
    {
        prepare(); const double quiet = 0.25 * std::pow(10.0, -6.0 / 20); output(0.25 + quiet * 2);
        auto* initial = &runtime(); const int preparations = preparations_;
        track("a", -6); require(&runtime() == initial && preparations_ == preparations, "Mixer adjustment replaced routed runtime");
        output(0.25 + quiet + quiet * std::pow(10.0, -6.0 / 20));
        auto send = session_->editor().snapshot().project->routes.at("a-fx"); send.preFader = false;
        plan(project::SetRoute { "a-fx", send }); output(0.25 + quiet * 2 * std::pow(10.0, -6.0 / 20));
        apply(project::Undo {}); apply(project::Undo {}); require(*session_->editor().snapshot().project == original_, "Route Undo changed model"); output(0.25 + quiet * 2);
        track("bus", 0, false, true); output(quiet); apply(project::Undo {});
        track("a", 0, false, true); output(quiet * 2); apply(project::Undo {});
        track("bus", 0, true); output(0.25 + quiet); apply(project::Undo {});
        track("a", 0, true); output(0.25); apply(project::Undo {});
        plan(project::SetRoute { "master-send", { "a", {}, project::RouteKind::send, -6, false }, project::PutMode::create });
        require(te::getAudioTracks(runtime().edit()).size() == 5 && session_->editor().snapshot().project->tracks.size() == 4, "Master send summing leaked into model or was not created"); output(0.25 + quiet * 3);
        apply(project::Undo {}); plan(project::SetRoute { "bus-out", { "bus", "fx" } }); output(0.25 + quiet * 2);
        const auto before = session_->editor().snapshot(); auto* previous = &runtime();
        const auto rejected = session_->execute({ "cycle", before.generation, before.revision, project::Apply { { project::Put<project::Route> { "fx-out", { "fx", "bus" }, project::PutMode::replace } } } });
        require(!rejected.accepted && rejected.errors.front().code == "routing_cycle" && session_->editor().snapshot().project == before.project && &runtime() == previous, "Cycle altered the graph/model");
        apply(project::Undo {}); plan(project::RemoveTrack { "bus" }); output(0.25 + quiet * 2);
        apply(project::Undo {}); require(*session_->editor().snapshot().project == original_, "Bus delete Undo lost routes");
        auto capture = stored(storage::captureProjectSnapshot(session_->editor(), runtime().pluginSnapshots()));
        stored(storage::saveProjectSnapshot(capture, session_->editor().snapshot(), store_, {})); const auto saved = stored(store_.load());
        require(saved.project == original_, "Saved routing differs from model"); stored(session_->open(saved.project, "routing-reopened")); output(0.25 + quiet * 2);
    }
    void timerCallback() override
    {
        stopTimer();
        try { run(); completion_(true, juce::String(renders_) + " routing renders passed: output/send gains, pre/post fader, solo/mute path isolation, master send, nested buses, cycles, delete/Undo and reopen"); }
        catch (const std::exception& error) { completion_(false, juce::String::fromUTF8(error.what())); }
    }
    std::function<void(bool, juce::String)> completion_;
    juce::File folder_ = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("ayotbi-routing-" + juce::Uuid().toString());
    storage::ProjectStore store_ { std::filesystem::u8path(folder_.getChildFile("song").getFullPathName().toStdString()) };
    std::unique_ptr<te::Engine> engine_;
    std::unique_ptr<session::ProjectSession> session_;
    project::Project original_;
    int requests_ = 0, renders_ = 0, preparations_ = 0;
};
}
std::unique_ptr<juce::Timer> startRoutingWorkflow(std::function<void(bool, juce::String)> completion) { return std::make_unique<RoutingWorkflow>(std::move(completion)); }
}
