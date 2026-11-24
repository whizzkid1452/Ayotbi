#include "RenderJob.h"
#include "plugins/PluginCatalogue.h"
#include "project/MissingPlugins.h"
#include "engine/ProjectEngineBehaviour.h"
#include "storage/FileIO.h"
#include <ayotbi/BuildInfo.h>

#include <algorithm>
#include <set>

namespace ayotbi::render {
namespace {
namespace te = tracktion::engine;
using Json = nlohmann::json;
std::filesystem::path path(const juce::File& file) { return std::filesystem::u8path(file.getFullPathName().toStdString()); }
void require(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
class Behaviour final : public ayotbi::engine::ProjectEngineBehaviour {
public:
    bool autoInitialiseDeviceManager() override { return false; }
    bool shouldOpenAudioInputByDefault() override { return false; }
    bool addSystemAudioIODeviceTypes() override { return false; }
    bool shouldBypassedPluginsBeRemovedFromPlaybackGraph() override { return false; }
};
class Properties final : public te::PropertyStorage {
public:
    explicit Properties(juce::File folder) : PropertyStorage("AyotbiRender"), folder_(std::move(folder)) {}
    juce::File getAppCacheFolder() override { return folder_; }
    juce::File getAppPrefsFolder() override { return folder_; }
private:
    juce::File folder_;
};

class Application final : public juce::JUCEApplication, private juce::AsyncUpdater {
public:
    const juce::String getApplicationName() override { return "Ayotbi Render Worker"; }
    const juce::String getApplicationVersion() override { return juce::String(build::version.data()); }
    bool moreThanOneInstanceAllowed() override { return true; }
    void initialise(const juce::String& commandLine) override
    {
        const auto args = juce::StringArray::fromTokens(commandLine, true);
        if (args.size() != 2 || args[0] != "--job") { setApplicationReturnValue(2); quit(); return; }
        folder_ = juce::File(args[1].unquoted());
        try {
            const auto job = Json::parse(storage::detail::readText(path(folder_.getChildFile("job.json")), 8 * 1024 * 1024));
            require(job.at("version") == 1, "지원하지 않는 렌더 작업입니다.");
            store_ = std::make_unique<storage::ProjectStore>(std::filesystem::u8path(job.at("projectFolder").get<std::string>()));
            auto loaded = store_->load();
            if (const auto* error = std::get_if<storage::StoreError>(&loaded)) throw std::runtime_error(error->message);
            const auto saved = std::get<storage::StoredProject>(std::move(loaded));
            require(saved.documentHash == job.at("documentHash").get<std::string>(), "렌더 준비 중 저장 파일이 변경되었습니다.");
            sourceDocumentHash_ = saved.documentHash;
            source_ = saved.project;
            sourceHash_ = textHash(canonicalProject(source_));
            require(sourceHash_ == job.at("sourceHash").get<std::string>(), "렌더 원본 해시가 다릅니다.");
            const auto planned = project::planRender(source_, readSettings(job.at("settings")));
            require(std::holds_alternative<project::RenderPlan>(planned), "렌더 범위·설정이 유효하지 않습니다."); plan_ = std::get<project::RenderPlan>(planned);
            require(job.at("plugins").is_array() && job.at("plugins").size() <= 4096, "플러그인 목록이 유효하지 않습니다.");
            for (const auto& plugin : job.at("plugins")) {
                auto xml = juce::XmlDocument::parse(juce::String(plugin.at("xml").get<std::string>())); juce::PluginDescription description;
                require(xml && description.loadFromXml(*xml) && description.pluginFormatName == "VST3", "플러그인 설명이 유효하지 않습니다.");
                require(registry_.emplace(plugin.at("identity").get<std::string>(), std::move(description)).second, "플러그인 식별자가 중복되었습니다.");
            }
            missing_ = plugins::missingVst3Instances(source_, registry_);
            for (const auto& [id, plugin] : source_.plugins)
                require(missing_.contains(id) || plugin.stateHash.has_value(), "플러그인 전체 상태가 없는 저장본입니다. 프로젝트를 다시 저장해주세요.");
            for (std::size_t index = 0; index < plan_.settings.outputCount(); ++index) {
                const auto target = plan_.settings.trackForOutput(index);
                const auto dependencies = plan_.settings.mixingStems
                    ? project::missingMixingStemInputs(source_, missing_, *target)
                    : project::missingRenderInputs(source_, missing_, target);
                if (dependencies.empty()) continue;
                const auto name = target ? source_.tracks.at(*target).name : std::string("전체 믹스");
                throw std::runtime_error(name + " 출력에 필요한 VST3가 없습니다: " + source_.plugins.at(*dependencies.begin()).identifier);
            }
            engine_ = std::make_unique<te::Engine>(std::make_unique<Properties>(folder_.getChildFile("worker-cache")), nullptr, std::make_unique<Behaviour>());
            for (const auto& [identity, description] : registry_) { (void) identity; engine_->getPluginManager().knownPluginList.addType(description); }
            storage::detail::atomicWrite(path(folder_), path(folder_.getChildFile("source.json")), canonicalProject(source_));
            triggerAsyncUpdate();
        } catch (const std::exception& error) { fail(error.what()); }
    }
    void shutdown() override
    {
        cancelPendingUpdate(); task_.reset(); rendering_.reset(); runtime_.reset(); engine_.reset();
        if (folder_.isDirectory()) folder_.getChildFile("worker-cache").deleteRecursively();
    }
private:
    void json(const char* name, const Json& value) { storage::detail::atomicWrite(path(folder_), path(folder_.getChildFile(name)), value.dump(2)); }
    void fail(const std::string& message)
    {
        try { json("error.json", { { "error", message } }); } catch (const std::exception& error) { juce::Logger::writeToLog(juce::String::fromUTF8(error.what())); }
        setApplicationReturnValue(1); quit();
    }
    project::Project outputModel() const
    {
        const auto& settings = plan_.settings;
        if (!settings.mixingStems) {
            const auto target = settings.trackForOutput(output_);
            return target ? project::isolateRenderTrack(source_, *target) : source_;
        }

        const auto& selection = *settings.mixingStems;
        const auto& trackId = output_ == 2 ? selection.returnBusId : selection.sourceTrackId;
        auto model = project::isolateMixingStem(source_, trackId);
        if (output_ != 0) return model;

        auto& track = model.tracks.at(trackId);
        track.frozen.reset();
        track.gainDb = 0.0;
        track.pan = 0.0;
        std::set<project::Id> removedEffects;
        std::erase_if(track.pluginChain, [&](const auto& pluginId) {
            const auto& plugin = model.plugins.at(pluginId);
            const auto description = registry_.find(plugin.identifier);
            if (track.kind == project::TrackKind::midi && description != registry_.end() && description->second.isInstrument)
                return false;

            removedEffects.insert(pluginId);
            model.plugins.erase(pluginId);
            return true;
        });
        std::erase_if(model.automation, [&](const auto& entry) {
            const auto& lane = entry.second;
            return lane.target == project::AutomationTarget::pluginParameter ? removedEffects.contains(lane.targetId)
                : lane.targetId == trackId;
        });
        return model;
    }

    void prepareOutput()
    {
        project::ProjectSnapshot snapshot { std::make_shared<const project::Project>(outputModel()), "render", 0 };
        const auto& settings = plan_.settings;
        const auto cutoff = settings.tailSeconds > 0 ? std::optional(settings.endSeconds) : std::nullopt;
        runtime_ = std::make_unique<engine::TracktionProjectRuntime>(*engine_, snapshot, *store_, registry_, std::nullopt, cutoff, missing_);
        auto& edit = runtime_->edit();
        require(engine_->getDeviceManager().deviceManager.getCurrentAudioDevice() == nullptr, "오프라인 렌더에서 장치가 열렸습니다.");
        name_ = outputFileName(settings, output_);
        te::Renderer::Parameters parameters(edit); parameters.destFile = folder_.getChildFile(name_);
        format_ = outputFormat(settings.format);
        parameters.audioFormat = format_.get();
        parameters.bitDepth = settings.bitDepth;
        parameters.sampleRateForAudio = settings.sampleRateHz; parameters.blockSizeForAudio = settings.blockSize;
        const auto renderEnd = static_cast<double>(plan_.firstFrame + plan_.frames) / settings.sampleRateHz;
        parameters.time = { tracktion::TimePosition::fromSeconds(settings.beginSeconds), tracktion::TimePosition::fromSeconds(renderEnd) };
        parameters.shouldNormalise = settings.normalisePeak;
        parameters.normaliseToLevelDb = -1.0f;
        parameters.ditheringEnabled = settings.dither;
        parameters.tracksToDo = te::toBitSet(te::getAllTracks(edit));
        parameters.usePlugins = true;
        parameters.useMasterPlugins = !settings.mixingStems;
        parameters.canRenderInMono = settings.channels == 1; parameters.mustRenderInMono = settings.channels == 1;
        parameters.checkNodesForAudio = false;
        rendering_ = std::make_unique<te::Edit::ScopedRenderStatus>(edit, true);
        task_ = std::make_unique<te::Renderer::RenderTask>("Audio export", parameters, nullptr, nullptr);
    }
    void handleAsyncUpdate() override
    {
        try {
            if (!task_) prepareOutput();
            const auto status = task_->runJob();
            require(task_->errorMessage.isEmpty(), task_->errorMessage.toRawUTF8());
            const auto outputCount = plan_.settings.outputCount();
            const int percent = static_cast<int>(100 * (static_cast<float>(output_) + task_->getCurrentTaskProgress()) / outputCount);
            if (percent != percent_) {
                writeRenderProgress(folder_, percent / 100.0);
                percent_ = percent;
            }
            if (status == juce::ThreadPoolJob::jobNeedsRunningAgain) { triggerAsyncUpdate(); return; }
            task_.reset(); rendering_.reset(); runtime_.reset();
            outputs_.push_back(inspectAudio(folder_.getChildFile(name_), plan_));
            if (++output_ < outputCount) { triggerAsyncUpdate(); return; }
            Json plugins = Json::array();
            for (const auto& [id, plugin] : source_.plugins) {
                Json entry { { "id", id }, { "identity", plugin.identifier }, { "stateHash", plugin.stateHash ? Json(*plugin.stateHash) : Json(nullptr) },
                    { "bypassed", plugin.bypassed } };
                if (missing_.contains(id)) {
                    entry["unavailable"] = true;
                    entry["version"] = nullptr;
                } else {
                    entry["version"] = registry_.at(plugin.identifier).version.toStdString();
                }
                plugins.push_back(std::move(entry));
            }
            const auto& settings = plan_.settings;
            const auto standardVersion = settings.format == project::RenderFormat::wav
                ? wavRenderPackageVersion : multiFormatRenderPackageVersion;
            const auto version = !settings.includeMix || !missing_.empty() ? independentStemPackageVersion
                : settings.mixingStems ? mixingStemsRenderPackageVersion : standardVersion;
            json("render.json", { { "version", version }, { "complete", true },
                { "sourceHash", sourceHash_ }, { "sourceDocumentHash", sourceDocumentHash_ }, { "settings", settingsJson(plan_.settings) },
                { "outputs", outputs_ }, { "plugins", plugins }, { "environment", { { "appVersion", build::version }, { "juce", build::juceRevision },
                    { "tracktion", build::tracktionRevision }, { "patch", build::tracktionPatchSha256 },
                    { "os", juce::SystemStats::getOperatingSystemName().toStdString() }, { "cpu", juce::SystemStats::getCpuVendor().toStdString() },
                    { "pointerBits", static_cast<int>(sizeof(void*) * 8) } } } });
            quit();
        } catch (const std::exception& error) { fail(error.what()); }
    }
    juce::File folder_;
    project::Project source_;
    project::RenderPlan plan_;
    std::string sourceHash_, sourceDocumentHash_, name_;
    engine::PluginRegistry registry_;
    std::set<project::Id> missing_;
    std::unique_ptr<storage::ProjectStore> store_;
    std::unique_ptr<te::Engine> engine_;
    std::unique_ptr<engine::TracktionProjectRuntime> runtime_;
    std::unique_ptr<te::Edit::ScopedRenderStatus> rendering_;
    std::unique_ptr<juce::AudioFormat> format_;
    std::unique_ptr<te::Renderer::RenderTask> task_;
    Json outputs_ = Json::array();
    std::size_t output_ = 0;
    int percent_ = -1;
};
}
}
START_JUCE_APPLICATION(ayotbi::render::Application)
