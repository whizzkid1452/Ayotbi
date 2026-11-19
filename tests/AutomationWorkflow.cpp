#include "AutomationWorkflow.h"
#include "desktop/DesktopController.h"
#include "engine/TracktionProjectRuntime.h"
#include "engine/AutomationRuntime.h"
#include "plugins/PluginCatalogue.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <thread>

namespace ayotbi::desktop::testing {

struct AutomationWorkflowAccess {
    static tracktion::engine::HostedAudioDeviceInterface& hosted(DesktopController& controller)
    {
        auto& devices = controller.engine_->getDeviceManager();
        auto& host = devices.getHostedAudioDeviceInterface();
        tracktion::engine::HostedAudioDeviceInterface::Parameters configuration;
        configuration.sampleRate = 48000;
        configuration.blockSize = 256;
        configuration.inputChannels = 0;
        configuration.outputChannels = 2;
        host.initialise(configuration);
        host.prepareToPlay(48000, 256);
        controller.devicesReady_ = true;
        return host;
    }

    static juce::HostedAudioProcessorParameter* parameter(DesktopController& controller, const project::AutomationAddress& address)
    {
        for (auto* plugin : tracktion::engine::getAllPlugins(controller.runtime().edit(), false)) {
            if (plugin->state.getProperty("ayotbiId").toString().toStdString() != address.targetId) continue;

            auto* target = dynamic_cast<tracktion::engine::ExternalPlugin*>(plugin);
            if (!target || !target->getAudioPluginInstance()) return nullptr;

            auto& processor = *target->getAudioPluginInstance();
            for (int index = 0; index < processor.getParameters().size(); ++index) {
                auto* hosted = processor.getHostedParameter(index);
                if (hosted && hosted->getParameterID().toStdString() == address.parameterId) return hosted;
            }
        }
        return nullptr;
    }
};

namespace {
namespace te = tracktion::engine;
void require(bool valid, const std::string& message) { if (!valid) throw std::runtime_error(message); }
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
    explicit Properties(juce::File folder) : PropertyStorage("AyotbiAutomationTest"), folder_(std::move(folder)) {}
    juce::File getAppCacheFolder() override { return folder_; }
    juce::File getAppPrefsFolder() override { return folder_; }
private:
    juce::File folder_;
};
class HostedModeWorkflow {
public:
    explicit HostedModeWorkflow(const juce::File& folder)
        : controller_(folder.getChildFile("mode-song"), folder.getChildFile("mode-catalogue.xml")),
          host_(AutomationWorkflowAccess::hosted(controller_))
    {
        controller_.addMidiTrack();
        const auto track = controller_.snapshot().project->trackOrder.front();
        controller_.scanInstrument(plugins::bundledSine(), track);
        audio_ = std::thread([this] {
            juce::AudioBuffer<float> block(2, 256);
            juce::MidiBuffer midi;
            auto next = std::chrono::steady_clock::now();
            while (!stopping_.load()) {
                block.clear();
                host_.processBlock(block, midi);
                next += std::chrono::microseconds(5333);
                std::this_thread::sleep_until(next);
            }
        });
    }

    ~HostedModeWorkflow()
    {
        stopping_.store(true);
        audio_.join();
    }

    bool tick()
    {
        require(juce::Time::getMillisecondCounterHiRes() <= deadline_, "Hosted automation mode timed out: " + controller_.status().toStdString());
        switch (stage_) {
        case Stage::load: {
            if (controller_.busy()) return false;

            const auto source = controller_.snapshot();
            require(source.project->plugins.size() == 1, "Could not attach the hosted VST3");
            const auto& id = source.project->plugins.begin()->first;
            const auto parameters = controller_.pluginParameters(id);
            const auto gain = std::ranges::find_if(parameters, [](const auto& candidate) { return candidate.second == "Gain"; });
            require(gain != parameters.end(), "VST3 has no gain parameter");
            address_ = { project::AutomationTarget::pluginParameter, id, gain->first };
            require(controller_.openPluginEditor(id, source), "Could not open the VST3 editor");
            require(controller_.armAutomationRecording(address_, AutomationRecordMode::read, 0.45), "Read mode failed");
            gesture(0.45f, true, true);
            stage_ = Stage::start;
            return false;
        }
        case Stage::start: {
            const auto source = controller_.snapshot();
            require(source.project->automation.empty(), "Read mode wrote a curve");
            const auto& parameters = source.project->plugins.at(address_.targetId).parameters;
            if (!parameters.contains(address_.parameterId)) return false;

            controller_.playPause();
            stage_ = Stage::armTouch;
            return false;
        }
        case Stage::armTouch:
            if (controller_.busy() || !controller_.playing()) return false;

            require(controller_.armAutomationRecording(address_, AutomationRecordMode::touch, 0.45) && !controller_.automationRecording(),
                "Touch started before an editor gesture");
            gesture(0.61f, true, false);
            require(controller_.automationRecording(), "The native editor did not start Touch recording");
            threshold_ = controller_.positionSeconds() + 0.15;
            stage_ = Stage::finishTouch;
            return false;
        case Stage::finishTouch:
            if (controller_.positionSeconds() < threshold_) return false;

            gesture(0.72f, false, true);
            stage_ = Stage::armLatch;
            return false;
        case Stage::armLatch: {
            if (controller_.busy() || !controller_.playing()) return false;

            const auto& recorded = lane();
            require(std::ranges::any_of(recorded.points, [](const auto& point) { return std::abs(point.second.value - 0.72) < 0.001; }),
                "Touch release did not apply the recorded VST3 curve");
            require(controller_.automationArmed(), "Touch did not return to ready state after release");
            controller_.cancelAutomationRecording();
            require(controller_.armAutomationRecording(address_, AutomationRecordMode::latch, 0.72) && !controller_.automationRecording(),
                "Latch started before an editor gesture");
            gesture(0.37f, true, true);
            require(controller_.automationRecording(), "Latch stopped on gesture release");
            threshold_ = controller_.positionSeconds() + 0.18;
            stage_ = Stage::finishLatch;
            return false;
        }
        case Stage::finishLatch:
            if (controller_.positionSeconds() < threshold_) return false;

            require(controller_.finishAutomationRecording(), "Latch could not finish");
            require(std::ranges::any_of(lane().points, [](const auto& point) { return std::abs(point.second.value - 0.37) < 0.001; }),
                "Latch did not keep the held value");
            controller_.playPause();
            stage_ = Stage::startWrite;
            return false;
        case Stage::startWrite:
            if (controller_.busy() || !controller_.playing()) return false;

            beforeWrite_ = controller_.snapshot().project;
            require(controller_.armAutomationRecording(address_, AutomationRecordMode::write, 0.53)
                && controller_.automationRecording(), "Write did not begin without a gesture");
            threshold_ = controller_.positionSeconds() + 0.15;
            stage_ = Stage::finishWrite;
            return false;
        case Stage::finishWrite:
            if (controller_.positionSeconds() < threshold_) return false;

            require(controller_.finishAutomationRecording(), "Write could not finish");
            require(std::ranges::any_of(lane().points, [](const auto& point) { return std::abs(point.second.value - 0.53) < 0.001; }),
                "Write did not insert the held value");
            require(controller_.execute(project::Undo {}) && *controller_.snapshot().project == *beforeWrite_,
                "One Undo did not restore the automation before Write");
            controller_.save();
            stage_ = Stage::saved;
            return false;
        case Stage::saved:
            if (controller_.busy()) return false;

            require(!controller_.dirty(), "The native VST3 automation did not save");
            controller_.open(controller_.folder());
            stage_ = Stage::reopened;
            return false;
        case Stage::reopened:
            if (controller_.busy()) return false;

            require(!controller_.dirty() && !controller_.canUndo()
                && controller_.snapshot().project->automation == beforeWrite_->automation,
                "Reopening discarded one or more native VST3 gestures");
            return true;
        }
        return false;
    }

private:
    void gesture(float value, bool begin, bool end)
    {
        auto* parameter = AutomationWorkflowAccess::parameter(controller_, address_);
        require(parameter != nullptr, "The hosted VST3 parameter disappeared");
        if (begin) parameter->beginChangeGesture();
        parameter->setValueNotifyingHost(value);
        if (end) parameter->endChangeGesture();
    }

    const project::AutomationLane& lane() const
    {
        const auto source = controller_.snapshot();
        require(source.project->automation.size() == 1, "Expected one recorded VST3 automation lane");
        return source.project->automation.begin()->second;
    }

    enum class Stage { load, start, armTouch, finishTouch, armLatch, finishLatch, startWrite, finishWrite, saved, reopened };
    DesktopController controller_;
    tracktion::engine::HostedAudioDeviceInterface& host_;
    std::atomic_bool stopping_ { false };
    std::thread audio_;
    Stage stage_ = Stage::load;
    project::AutomationAddress address_;
    std::shared_ptr<const project::Project> beforeWrite_;
    double threshold_ = 0;
    const double deadline_ = juce::Time::getMillisecondCounterHiRes() + 18000;
};

class Workflow final : public juce::Timer {
public:
    Workflow(juce::File plugin, std::function<void(bool, juce::String)> completion) : plugin_(std::move(plugin)), completion_(std::move(completion)) { startTimer(1); }
    ~Workflow() override { stopTimer(); modes_.reset(); session_.reset(); engine_.reset(); folder_.deleteRecursively(); }
private:
    engine::TracktionProjectRuntime& runtime() { return dynamic_cast<engine::TracktionProjectRuntime&>(session_->runtime()); }
    juce::AudioBuffer<float> render()
    {
        auto& edit = runtime().edit(); const auto file = folder_.getChildFile("render-" + juce::String(++renders_) + ".wav");
        te::Renderer::Parameters settings(edit); settings.destFile = file; settings.audioFormat = edit.engine.getAudioFileFormatManager().getWavFormat(); settings.bitDepth = 24;
        settings.sampleRateForAudio = 48000; settings.blockSizeForAudio = 128; settings.time = { tracktion::TimePosition::fromSeconds(0), tracktion::TimePosition::fromSeconds(2) };
        settings.tracksToDo = te::toBitSet(te::getAllTracks(edit)); settings.usePlugins = true; settings.useMasterPlugins = true; settings.canRenderInMono = false;
        {
            te::Edit::ScopedRenderStatus rendering(edit, true); te::Renderer::RenderTask task("Automation validation", settings, nullptr, nullptr);
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 10000;
            while (task.runJob() == juce::ThreadPoolJob::jobNeedsRunningAgain) require(task.errorMessage.isEmpty() && juce::Time::getMillisecondCounterHiRes() < deadline, "Automation render failed or timed out");
            require(task.errorMessage.isEmpty() && file.existsAsFile(), "Automation WAV was not produced");
        }
        juce::WavAudioFormat wav; std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(file.createInputStream().release(), true));
        require(reader && reader->sampleRate == 48000 && reader->numChannels == 2 && reader->lengthInSamples == 96000, "Automation WAV metadata differs");
        juce::AudioBuffer<float> result(2, 96000); require(reader->read(&result, 0, 96000, 0, true, true), "Cannot decode automation WAV"); return result;
    }
    void level(const juce::AudioBuffer<float>& audio, int sample, double left, double right)
    {
        for (int channel = 0; channel < 2; ++channel) for (int offset = 0; offset < 1024; ++offset) {
            const auto value = audio.getSample(channel, sample + offset); const double expected = channel == 0 ? left : right;
            require(std::isfinite(value) && std::abs(value - expected) < 0.001, "Automation render " + std::to_string(renders_) + " sample " + std::to_string(sample) + " channel " + std::to_string(channel) + " expected " + std::to_string(expected) + " got " + std::to_string(value));
        }
    }
    void apply(project::EditAction action)
    {
        const auto source = session_->editor().snapshot(); const auto result = session_->execute({ "edit-" + std::to_string(++requests_), source.generation, source.revision, std::move(action) });
        require(result.accepted, result.errors.empty() ? "Automation edit rejected" : result.errors.front().message);
    }
    void prepare()
    {
        require(folder_.createDirectory().wasOk(), "Cannot create automation test folder");
        engine_ = std::make_unique<te::Engine>(std::make_unique<Properties>(folder_.getChildFile("engine")), nullptr, std::make_unique<Behaviour>());
        auto& manager = engine_->getPluginManager(); juce::OwnedArray<juce::PluginDescription> descriptions;
        for (auto* format : manager.pluginFormatManager.getFormats()) if (format->getName() == "VST3") format->findAllTypesForFile(descriptions, plugin_.getFullPathName());
        require(descriptions.size() == 1 && descriptions[0]->name == "Ayotbi Test Gain", "Controlled automation plugin is unavailable");
        const auto description = *descriptions[0]; manager.knownPluginList.addType(description); juce::String error;
        auto probe = manager.pluginFormatManager.createPluginInstance(description, 48000, 128, error);
        require(probe != nullptr, "Cannot instantiate the controlled automation plugin");
        std::string first;
        for (int index = 0; index < probe->getParameters().size(); ++index) {
            const auto name = probe->getParameters()[index]->getName(128);
            if (name == "Gain") first = probe->getHostedParameter(index)->getParameterID().toStdString();
            if (name == "Automation trim") stableParameter_ = probe->getHostedParameter(index)->getParameterID().toStdString();
        }
        require(!first.empty() && !stableParameter_.empty() && stableParameter_ != first, "Controlled gain/trim stable IDs are unavailable"); probe.reset();
        const auto identity = plugins::pluginIdentity(description); registry_.emplace(identity, description);
        const auto file = folder_.getChildFile("dc.wav"); juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(file.createOutputStream().release(), 48000, 2, 24, {}, 0));
        require(writer != nullptr, "Cannot write automation fixture"); juce::AudioBuffer<float> audio(2, 96000);
        for (int channel = 0; channel < 2; ++channel) juce::FloatVectorOperations::fill(audio.getWritePointer(channel), 0.25f, 96000);
        require(writer->writeFromAudioSampleBuffer(audio, 0, 96000), "Cannot finish automation fixture"); writer.reset();
        const auto hash = stored(store_.importContent(storage::ContentKind::audio, file.getFullPathName().toStdString()));
        project::Project model; model.id = "automation"; project::Track track; track.name = "Audio"; track.pluginChain = { "plugin" };
        model.tracks.emplace("track", track); model.trackOrder = { "track" }; model.routes.emplace("out", project::Route { "track" });
        model.assets.emplace(hash, project::AudioAsset { 48000, 2, { 96000 } }); model.audioClips.emplace("clip", project::AudioClip { "track", hash, {}, {}, { 96000 } });
        model.plugins.emplace("plugin", project::Plugin { project::PluginFormat::vst3, identity, {}, { { first, 1 }, { stableParameter_, 0.5 } } });
        model.automation.emplace("gain", project::AutomationLane { project::AutomationTarget::trackGain, "track", {}, {
            { "gain-a", { {}, -6 } }, { "gain-b", { { 960 }, -6 } }, { "gain-c", { { 1920 }, 0 } }, { "gain-d", { { 2880 }, 0 } } } });
        model.automation.emplace("pan", project::AutomationLane { project::AutomationTarget::trackPan, "track", {}, {
            { "pan-a", { {}, -1 } }, { "pan-b", { { 960 }, -1 } }, { "pan-c", { { 1920 }, 1 } }, { "pan-d", { { 2880 }, 1 } } } });
        model.automation.emplace("trim", project::AutomationLane { project::AutomationTarget::pluginParameter, "plugin", stableParameter_, {
            { "trim-a", { {}, 0.5 } }, { "trim-b", { { 960 }, 0.5 } }, { "trim-c", { { 1920 }, 0.25 } }, { "trim-d", { { 2880 }, 0.25 } } } });
        original_ = model;
        session_ = std::make_unique<session::ProjectSession>(model, "automation-generation", [this](const project::ProjectSnapshot& source) -> storage::StoreResult<std::unique_ptr<session::ProjectRuntime>> {
            return std::unique_ptr<session::ProjectRuntime>(std::make_unique<engine::TracktionProjectRuntime>(*engine_, source, store_, registry_));
        });
    }
    void run()
    {
        prepare(); const double quiet = std::pow(10.0, -6.0 / 20); const project::AutomationAddress address { project::AutomationTarget::pluginParameter, "plugin", stableParameter_ };
        auto parameter = engine::automationParameter(runtime().edit(), address);
        require(parameter->getCurve().getNumPoints() == 4 && !runtime().edit().getAutomationRecordManager().isWritingAutomation(), "Native automation curve or write policy differs");
        for (int index = 0; index < 4; ++index) require(parameter->getCurve().state.getChild(index).getProperty("ayotbiId").toString().toStdString() == "trim-" + std::string(1, static_cast<char>('a' + index)), "Native point lost model ID");
        const auto baseline = render(); level(baseline, 12000, 0.25 * quiet, 0); level(baseline, 60000, 0, 0.125); level(baseline, 84000, 0, 0.125);
        const auto source = session_->editor().snapshot();
        {
            engine::AutomationWrite write(runtime().edit(), address); write.setValue(0.8);
            require(parameter->getCurve().bypass.get() && std::abs(parameter->getCurrentExplicitValue() - 0.8f) < 0.00001f, "Record preview did not bypass only the selected target");
            level(render(), 12000, 0.4 * quiet, 0);
            require(session_->editor().snapshot().project == source.project && session_->editor().snapshot().revision == source.revision && !session_->editor().canUndo(), "Record preview changed model or Undo");
        }
        require(!parameter->getCurve().bypass.get(), "Cancelling preview did not restore automation read"); level(render(), 12000, 0.25 * quiet, 0);
        parameter = nullptr;
        project::AutomationTake take { "trim", address, {}, {}, {} };
        for (int index = 0; index <= 2; ++index) require(project::recordAutomationSample(take,
            { "record-" + std::to_string(index), "held-" + std::to_string(index), { index * 960 }, index == 0 ? 0.8 : 0.4 }).empty(), "Capture rejected normalized values");
        auto planned = project::planAutomationTake(*source.project, take); require(std::holds_alternative<project::Apply>(planned), "Recorded take could not be planned");
        apply(std::get<project::Apply>(std::move(planned))); level(render(), 12000, 0.4 * quiet, 0);
        require(session_->editor().snapshot().project->automation.at("trim").points.at("trim-d") == original_.automation.at("trim").points.at("trim-d"), "Recorded range changed an outside ID");
        parameter = nullptr; apply(project::Undo {}); require(*session_->editor().snapshot().project == original_, "Recording Undo did not restore exact IDs and links");
        const auto restored = render(); level(restored, 60000, 0, 0.125);
        for (int channel = 0; channel < 2; ++channel) for (int sample = 0; sample < 96000; ++sample) require(std::abs(restored.getSample(channel, sample) - baseline.getSample(channel, sample)) < 0.00002f, "Undo changed rendered automation samples");
        auto track = original_.tracks.at("track"); track.pluginChain.clear();
        apply(project::Apply { { project::Erase<project::AutomationLane> { "trim" }, project::Erase<project::Plugin> { "plugin" }, project::Put<project::Track> { "track", track, project::PutMode::replace } } });
        level(render(), 12000, 0.5 * quiet, 0); apply(project::Undo {}); level(render(), 60000, 0, 0.125);
        const auto before = session_->editor().snapshot(); auto* active = &runtime(); auto invalid = original_.automation.at("gain"); invalid.points.at("gain-a").position.value = 2000000000;
        const auto rejected = session_->execute({ "unsupported-time", before.generation, before.revision, project::Apply { { project::Put<project::AutomationLane> { "gain", invalid, project::PutMode::replace } } } });
        require(!rejected.accepted && session_->editor().snapshot().project == before.project && &runtime() == active, "Unsupported curve time altered model/runtime");
        auto captured = stored(storage::captureProjectSnapshot(session_->editor(), runtime().pluginSnapshots())); stored(storage::saveProjectSnapshot(captured, before, store_, {})); const auto saved = stored(store_.load());
        require(saved.project.automation == original_.automation, "Saved automation IDs or parameter links differ"); stored(session_->open(saved.project, "automation-reopened"));
        const auto reopened = render(); level(reopened, 12000, 0.25 * quiet, 0); level(reopened, 60000, 0, 0.125);
        require(engine_->getDeviceManager().deviceManager.getCurrentAudioDevice() == nullptr, "Automation render opened a physical device");
    }
    void timerCallback() override
    {
        try {
            if (!modes_) {
                run();
                modes_ = std::make_unique<HostedModeWorkflow>(folder_);
                startTimerHz(60);
                return;
            }
            if (!modes_->tick()) return;

            stopTimer();
            completion_(true, juce::String(renders_) + " automation renders, native VST3 Read/Touch/Latch/Write, and exact Undo passed");
        } catch (const std::exception& error) {
            stopTimer();
            completion_(false, juce::String::fromUTF8(error.what()));
        }
    }
    std::unique_ptr<HostedModeWorkflow> modes_;
    juce::File plugin_;
    std::function<void(bool, juce::String)> completion_;
    juce::File folder_ = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("ayotbi-automation-" + juce::Uuid().toString());
    storage::ProjectStore store_ { std::filesystem::u8path(folder_.getChildFile("song").getFullPathName().toStdString()) };
    std::unique_ptr<te::Engine> engine_; std::unique_ptr<session::ProjectSession> session_; engine::PluginRegistry registry_;
    project::Project original_; std::string stableParameter_; int requests_ = 0, renders_ = 0;
};
}
std::unique_ptr<juce::Timer> startAutomationWorkflow(juce::File plugin, std::function<void(bool, juce::String)> completion) { return std::make_unique<Workflow>(std::move(plugin), std::move(completion)); }
}
