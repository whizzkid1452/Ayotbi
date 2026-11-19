#include "RoutingRuntime.h"
#include <stdexcept>

namespace ayotbi::engine {
namespace te = tracktion::engine;
namespace {
void require(bool valid, const char* message) { if (!valid) throw std::runtime_error(message); }

struct SidechainLayout {
    int mainChannels;
    int keyChannels;
};

std::optional<SidechainLayout> sidechainLayout(const te::ExternalPlugin& plugin)
{
    const auto* processor = plugin.getAudioPluginInstance();
    if (!processor || processor->getBusCount(true) < 2) return {};

    const auto main = processor->getChannelCountOfBus(true, 0);
    const auto key = processor->getChannelCountOfBus(true, 1);
    if (main < 1 || main > 2 || key < 1 || key > 2) return {};

    return SidechainLayout { main, key };
}
}

bool hasSidechainInput(const te::ExternalPlugin& plugin)
{
    return sidechainLayout(plugin).has_value();
}

void configureSidechain(te::ExternalPlugin& plugin, const te::AudioTrack& track)
{
    const auto layout = sidechainLayout(plugin);
    require(layout.has_value(), "VST3 requires a mono or stereo main input and a mono or stereo first auxiliary input");

    plugin.setSidechainSourceID(track.itemID);
    // Tracktion reserves source channels 0 and 1 for the main signal, and 2 and 3 for the key.
    plugin.makeConnection(0, 0, nullptr);
    plugin.makeConnection(1, layout->mainChannels - 1, nullptr);
    plugin.makeConnection(2, layout->mainChannels, nullptr);
    plugin.makeConnection(3, layout->mainChannels + layout->keyChannels - 1, nullptr);
}

te::VolumeAndPanPlugin* mixerFader(te::AudioTrack& track)
{
    for (auto* plugin : track.pluginList.getPluginsOfType<te::VolumeAndPanPlugin>())
        if (static_cast<bool>(plugin->state.getProperty("ayotbiMixerFader"))) return plugin;
    return nullptr;
}

std::vector<RouteControl> prepareRouteControls(te::Edit& edit, const project::Project& project, const project::RoutingAudibility& audible)
{
    std::map<project::Id, RouteControl> controls;
    for (auto* track : te::getAudioTracks(edit)) for (auto* plugin : track->pluginList) {
        const auto id = plugin->state.getProperty("ayotbiRouteId").toString().toStdString();
        if (id.empty()) continue;
        const auto route = project.routes.find(id); require(route != project.routes.end(), "Unknown runtime route");
        const float gain = audible.routes.contains(id) ? static_cast<float>(route->second.gainDb) : -100.0f;
        auto* output = dynamic_cast<te::VolumeAndPanPlugin*>(plugin); auto* send = dynamic_cast<te::AuxSendPlugin*>(plugin);
        require((route->second.kind == project::RouteKind::output && output) || (route->second.kind == project::RouteKind::send && send), "Runtime route type mismatch");
        require(controls.emplace(id, RouteControl { output, send, gain }).second, "Duplicate runtime route");
    }
    require(controls.size() == project.routes.size(), "Runtime route is missing");
    std::vector<RouteControl> result; for (const auto& [id, control] : controls) { (void)id; result.push_back(control); }
    return result;
}
void applyRouteControls(const std::vector<RouteControl>& controls) noexcept
{
    for (const auto& control : controls)
        if (control.output) control.output->setVolumeDb(control.gainDb); else control.send->setGainDb(control.gainDb);
}

void configureRouting(te::Edit& edit, const project::Project& project)
{
    std::map<project::Id, te::AudioTrack*> tracks;
    for (auto* track : te::getAudioTracks(edit)) tracks.emplace(track->state.getProperty("ayotbiId").toString().toStdString(), track);
    std::map<project::Id, int> buses;
    for (const auto& [id, track] : project.tracks) if (track.kind == project::TrackKind::bus) buses.emplace(id, static_cast<int>(buses.size()));
    const bool masterSend = std::any_of(project.routes.begin(), project.routes.end(), [](const auto& entry) {
        return entry.second.kind == project::RouteKind::send && !entry.second.destinationTrackId;
    });
    if (masterSend) {
        edit.ensureNumberOfAudioTracks(static_cast<int>(project.tracks.size()) + 1);
        auto* master = te::getAudioTracks(edit).getLast();
        master->setName("Ayotbi internal master sends"); master->state.setProperty("ayotbiInternalMasterSend", true, nullptr);
        master->getVolumePlugin()->setPanLaw(te::PanLawLinear); buses.emplace(project::Id {}, static_cast<int>(buses.size())); tracks.emplace(project::Id {}, master);
    }
    for (const auto& [id, bus] : buses) {
        auto plugin = edit.getPluginCache().createNewPlugin(te::AuxReturnPlugin::xmlTypeName, {});
        auto* receiver = dynamic_cast<te::AuxReturnPlugin*>(plugin.get()); require(receiver != nullptr, "Cannot create bus return");
        receiver->busNumber = bus; tracks.at(id)->pluginList.insertPlugin(plugin, 0, nullptr);
        edit.setAuxBusName(bus, id.empty() ? "Master sends" : juce::String(project.tracks.at(id).name));
    }
    for (const auto& [id, route] : project.routes) {
        require(route.gainDb >= -60 && route.gainDb <= 6, "Routing gain range is -60 to +6 dB");
        auto& track = *tracks.at(route.sourceTrackId);
        if (route.kind == project::RouteKind::output) {
            if (route.destinationTrackId) track.getOutput().setOutputToTrack(tracks.at(*route.destinationTrackId));
            else track.getOutput().setOutputToDefaultDevice(false);
            auto plugin = edit.getPluginCache().createNewPlugin(te::VolumeAndPanPlugin::xmlTypeName, {});
            auto* volume = dynamic_cast<te::VolumeAndPanPlugin*>(plugin.get()); require(volume != nullptr, "Cannot create output gain");
            volume->setPanLaw(te::PanLawLinear); volume->smoothingRampTimeSeconds = 0.05;
            volume->state.setProperty("ayotbiRouteId", juce::String(id), nullptr);
            volume->state.setProperty("ayotbiOutputVolume", true, nullptr);
            track.pluginList.insertPlugin(plugin, -1, nullptr);
        } else {
            auto plugin = edit.getPluginCache().createNewPlugin(te::AuxSendPlugin::xmlTypeName, {});
            auto* send = dynamic_cast<te::AuxSendPlugin*>(plugin.get()); require(send != nullptr, "Cannot create send");
            send->busNumber = buses.at(route.destinationTrackId.value_or(project::Id {}));
            send->state.setProperty("ayotbiRouteId", juce::String(id), nullptr);
            auto* anchor = route.preFader ? static_cast<te::Plugin*>(mixerFader(track)) : static_cast<te::Plugin*>(track.getLevelMeterPlugin());
            const int index = track.pluginList.indexOf(anchor);
            require(anchor != nullptr && index >= 0, "Track fader or meter is missing");
            track.pluginList.insertPlugin(plugin, index, nullptr);
        }
    }
    applyRouteControls(prepareRouteControls(edit, project, project::routingAudibility(project)));
}
}
