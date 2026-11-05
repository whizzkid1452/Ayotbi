#include "TracktionProjectRuntime.h"
#include <cmath>
#include <limits>

namespace ayotbi::engine {
namespace te = tracktion::engine;
namespace {
bool onlyMixerChanged(const project::Project& before, const project::Project& after)
{
    if (before.id != after.id || before.schemaVersion != after.schemaVersion || before.name != after.name
        || before.ticksPerQuarter != after.ticksPerQuarter || before.sampleRateHz != after.sampleRateHz
        || before.tempoMap != after.tempoMap || before.timeSignatures != after.timeSignatures || before.trackOrder != after.trackOrder
        || before.assets != after.assets || before.audioClips != after.audioClips || before.patterns != after.patterns
        || before.midiClips != after.midiClips || before.plugins != after.plugins || before.routes != after.routes
        || before.automation != after.automation || before.tracks.size() != after.tracks.size()) return false;
    for (const auto& [id, previous] : before.tracks) {
        const auto found = after.tracks.find(id);
        if (found == after.tracks.end() || previous.name != found->second.name || previous.kind != found->second.kind
            || previous.pluginChain != found->second.pluginChain) return false;
    }
    return true;
}
bool validGain(double gain) { return std::isfinite(gain) && gain >= -60 && gain <= 6; }
}

class TracktionProjectRuntime::MixerUpdate final : public session::PreparedRuntimeUpdate {
public:
    struct TrackValue { te::VolumeAndPanPlugin* volume; project::Track model; };
    MixerUpdate(TracktionProjectRuntime& runtime, project::ProjectSnapshot target, std::vector<TrackValue> values,
        project::RoutingAudibility audibility, std::vector<RouteControl> routes)
        : runtime_(runtime), target_(std::move(target)), values_(std::move(values)), audibility_(std::move(audibility)), routes_(std::move(routes)) {}
    const project::ProjectSnapshot& target() const override { return target_; }
    void commit() noexcept override
    {
        for (const auto& value : values_) {
            value.volume->setVolumeDb(static_cast<float>(value.model.gainDb));
            // setPan adds a GUI dead zone around zero. The model stores the
            // exact normalized value, including imported values within it.
            value.volume->panParam->setParameter(static_cast<float>(value.model.pan), juce::sendNotification);
        }
        applyRouteControls(routes_); runtime_.audibility_ = std::move(audibility_);
        runtime_.edit_->getMasterVolumePlugin()->setVolumeDb(static_cast<float>(target_.project->masterGainDb));
        runtime_.edit_->state.setProperty("ayotbiRevision", static_cast<juce::int64>(target_.revision), nullptr);
        runtime_.source_ = target_;
    }
private:
    TracktionProjectRuntime& runtime_;
    project::ProjectSnapshot target_;
    std::vector<TrackValue> values_;
    project::RoutingAudibility audibility_;
    std::vector<RouteControl> routes_;
};

storage::StoreResult<std::unique_ptr<session::PreparedRuntimeUpdate>> TracktionProjectRuntime::prepareUpdate(const project::ProjectSnapshot& target)
{
    if (target.generation != source_.generation || !onlyMixerChanged(*source_.project, *target.project))
        return std::unique_ptr<session::PreparedRuntimeUpdate> {};
    if (edit_->getTransport().isRecording() || edit_->getTransport().isRecordingStopping())
        return storage::StoreError { "runtime_recording", "Stop recording before changing the mixer", {} };
    if (target.revision > static_cast<project::Revision>(std::numeric_limits<juce::int64>::max()) || !validGain(target.project->masterGainDb))
        return storage::StoreError { "mixer_range", "Mixer gain must be between -60 and +6 dB", {} };
    std::map<project::Id, te::AudioTrack*> tracks;
    for (auto* track : te::getAudioTracks(*edit_)) tracks.emplace(track->state.getProperty("ayotbiId").toString().toStdString(), track);
    std::vector<MixerUpdate::TrackValue> values;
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
    return std::unique_ptr<session::PreparedRuntimeUpdate>(std::make_unique<MixerUpdate>(*this, target, std::move(values), std::move(audibility), std::move(routes)));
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
