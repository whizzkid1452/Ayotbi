#include "TracktionProjectRuntime.h"
#include "PluginParameter.h"

#include <cmath>
#include <limits>

namespace ayotbi::engine {
namespace te = tracktion::engine;
namespace {
bool onlyControlsChanged(const project::Project& before, const project::Project& after)
{
    if (before.id != after.id || before.name != after.name
        || before.ticksPerQuarter != after.ticksPerQuarter || before.sampleRateHz != after.sampleRateHz
        || before.tempoMap != after.tempoMap || before.timeSignatures != after.timeSignatures || before.trackOrder != after.trackOrder
        || before.assets != after.assets || before.audioClips != after.audioClips || before.patterns != after.patterns
        || before.midiClips != after.midiClips || before.plugins.size() != after.plugins.size() || before.routes != after.routes
        || before.takeGroups != after.takeGroups || before.automation != after.automation || before.tracks.size() != after.tracks.size()) return false;
    for (const auto& [id, previous] : before.tracks) {
        const auto found = after.tracks.find(id);
        if (found == after.tracks.end() || previous.name != found->second.name || previous.kind != found->second.kind
            || previous.pluginChain != found->second.pluginChain || previous.frozen != found->second.frozen
            || previous.drumPads != found->second.drumPads) return false;
    }
    for (const auto& [id, previous] : before.plugins) {
        const auto found = after.plugins.find(id);
        if (found == after.plugins.end() || previous.format != found->second.format || previous.identifier != found->second.identifier
            || previous.stateHash != found->second.stateHash || previous.sidechainSource != found->second.sidechainSource) return false;
        if (previous.sidechainSource && before.tracks.at(*previous.sidechainSource).enabled != after.tracks.at(*previous.sidechainSource).enabled)
            return false;

        for (const auto& [parameterId, value] : previous.parameterSettings()) {
            (void)value;
            // Removing a setting returns to the blob or the plug-in's defaults.
            // Only preparing a fresh instance can restore that value reliably.
            if (!found->second.parameterSettings().contains(parameterId)) return false;
        }
    }
    return true;
}
bool validGain(double gain) { return std::isfinite(gain) && gain >= -60 && gain <= 6; }
}

class TracktionProjectRuntime::ControlsUpdate final : public session::PreparedRuntimeUpdate {
public:
    struct TrackValue { te::VolumeAndPanPlugin* volume; project::Track model; };
    struct PluginValue { te::ExternalPlugin* plugin; bool bypassed; };
    struct ParameterValue { juce::HostedAudioProcessorParameter* parameter; float value; };

    ControlsUpdate(TracktionProjectRuntime& runtime, project::ProjectSnapshot target, std::vector<TrackValue> values,
        project::RoutingAudibility audibility, std::vector<RouteControl> routes, std::vector<PluginValue> plugins,
        std::vector<ParameterValue> parameters)
        : runtime_(runtime), target_(std::move(target)), values_(std::move(values)), audibility_(std::move(audibility)),
          routes_(std::move(routes)), plugins_(std::move(plugins)), parameters_(std::move(parameters)) {}

    const project::ProjectSnapshot& target() const override { return target_; }
    void commit() noexcept override
    {
        if (target_.project == runtime_.source_.project) {
            runtime_.edit_->state.setProperty("ayotbiGeneration", juce::String(target_.generation), nullptr);
            runtime_.edit_->state.setProperty("ayotbiRevision", static_cast<juce::int64>(target_.revision), nullptr);
            runtime_.source_ = target_; return;
        }
        for (const auto& value : values_) {
            value.volume->setVolumeDb(static_cast<float>(value.model.gainDb));
            // setPan adds a GUI dead zone around zero. The model stores the
            // exact normalized value, including imported values within it.
            value.volume->panParam->setParameter(static_cast<float>(value.model.pan), juce::sendNotification);
        }
        applyRouteControls(routes_); runtime_.audibility_ = std::move(audibility_);
        for (const auto& value : plugins_) value.plugin->setEnabled(!value.bypassed);
        for (const auto& value : parameters_) {
            if (!juce::approximatelyEqual(value.parameter->getValue(), value.value))
                value.parameter->setValueNotifyingHost(value.value);
        }

        runtime_.edit_->getMasterVolumePlugin()->setVolumeDb(static_cast<float>(target_.project->masterGainDb));
        runtime_.edit_->state.setProperty("ayotbiRevision", static_cast<juce::int64>(target_.revision), nullptr);
        runtime_.edit_->state.setProperty("ayotbiGeneration", juce::String(target_.generation), nullptr);
        runtime_.source_ = target_;
    }
private:
    TracktionProjectRuntime& runtime_;
    project::ProjectSnapshot target_;
    std::vector<TrackValue> values_;
    project::RoutingAudibility audibility_;
    std::vector<RouteControl> routes_;
    std::vector<PluginValue> plugins_;
    std::vector<ParameterValue> parameters_;
};

storage::StoreResult<std::unique_ptr<session::PreparedRuntimeUpdate>> TracktionProjectRuntime::prepareUpdate(const project::ProjectSnapshot& target)
{
    if (renderedPlayback_) return storage::StoreError { "render_read_only", "렌더 청취 상태는 편집할 수 없습니다.", {} };
    // Partial playback has different routing and plugin membership than the editable document.
    if (!missingInstances_.empty()) return std::unique_ptr<session::PreparedRuntimeUpdate> {};
    if ((target.generation != source_.generation && (target.project != source_.project || target.revision != 0))
        || !onlyControlsChanged(*source_.project, *target.project))
        return std::unique_ptr<session::PreparedRuntimeUpdate> {};
    if (edit_->getTransport().isRecording() || edit_->getTransport().isRecordingStopping())
        return storage::StoreError { "runtime_recording", "Stop recording before changing the mixer", {} };
    if (target.revision > static_cast<project::Revision>(std::numeric_limits<juce::int64>::max()) || !validGain(target.project->masterGainDb))
        return storage::StoreError { "mixer_range", "Mixer gain must be between -60 and +6 dB", {} };
    std::map<project::Id, te::AudioTrack*> tracks;
    for (auto* track : te::getAudioTracks(*edit_)) tracks.emplace(track->state.getProperty("ayotbiId").toString().toStdString(), track);
    std::vector<ControlsUpdate::TrackValue> values;
    for (const auto& [id, model] : target.project->tracks) {
        if (!validGain(model.gainDb) || !std::isfinite(model.pan) || model.pan < -1 || model.pan > 1)
            return storage::StoreError { "mixer_range", "Track gain/pan is outside the supported range", {} };
        if (source_.project->tracks.at(id) == model) continue;
        const auto found = tracks.find(id);
        if (found == tracks.end() || !mixerFader(*found->second))
            return storage::StoreError { "mixer_track_missing", "Runtime mixer track is unavailable", {} };
        values.push_back({ mixerFader(*found->second), model });
    }
    if (!edit_->getMasterVolumePlugin()) return storage::StoreError { "mixer_master_missing", "Runtime master volume is unavailable", {} };
    auto audibility = project::routingAudibility(*target.project);
    auto routes = prepareRouteControls(*edit_, *target.project, audibility);
    std::vector<ControlsUpdate::PluginValue> plugins;
    std::vector<ControlsUpdate::ParameterValue> parameters;
    for (const auto& [id, plugin] : target.project->plugins) {
        const auto& previous = source_.project->plugins.at(id);
        const auto& before = previous.parameterSettings();
        const auto& after = plugin.parameterSettings();
        if (previous.bypassed == plugin.bypassed && before == after) continue;

        te::ExternalPlugin* external = nullptr;
        for (auto* track : te::getAudioTracks(*edit_)) for (auto* runtimePlugin : track->pluginList) {
            if (runtimePlugin->state.getProperty("ayotbiId").toString().toStdString() != id) continue;
            if (external) return storage::StoreError { "ambiguous_runtime_plugin", "Runtime plugin ID is duplicated", {} };
            external = dynamic_cast<te::ExternalPlugin*>(runtimePlugin);
            if (!external) return storage::StoreError { "invalid_runtime_plugin", "Runtime plugin type is invalid", {} };
        }
        if (!external || !external->getAudioPluginInstance())
            return storage::StoreError { "missing_runtime_plugin", "Runtime plugin is unavailable", {} };
        if (previous.bypassed != plugin.bypassed) plugins.push_back({ external, plugin.bypassed });

        for (const auto& [parameterId, setting] : after) {
            const auto prior = before.find(parameterId);
            if (prior != before.end() && prior->second == setting) continue;

            auto* parameter = findPluginParameter(*external->getAudioPluginInstance(), parameterId);
            if (!parameter) return storage::StoreError { "missing_plugin_parameter", "Runtime plugin parameter is unavailable: " + parameterId, {} };
            parameters.push_back({ parameter, static_cast<float>(setting) });
        }
    }
    return std::unique_ptr<session::PreparedRuntimeUpdate>(std::make_unique<ControlsUpdate>(
        *this, target, std::move(values), std::move(audibility), std::move(routes), std::move(plugins), std::move(parameters)));
}

MeterLevel TracktionProjectRuntime::readLevels(const project::Id& trackId)
{
    if (trackId.empty()) {
        auto* context = edit_->getCurrentPlaybackContext();
        masterMeter_.bind(context ? &context->masterLevels : nullptr);
        return masterMeter_.read();
    }
    for (auto* track : te::getAudioTracks(*edit_)) {
        if (track->state.getProperty("ayotbiId").toString().toStdString() != trackId) continue;
        auto& tap = meters_[trackId]; if (!tap) tap = std::make_unique<LevelTap>();
        auto* meter = track->getLevelMeterPlugin(); tap->bind(meter ? &meter->measurer : nullptr);
        const auto level = tap->read(); return audibility_.tracks.contains(trackId) ? level : MeterLevel {};
    }
    return {};
}
}
