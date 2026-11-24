#include "MissingPlugins.h"
#include "RenderPlan.h"
#include "RoutingEdit.h"

#include <algorithm>
#include <deque>
#include <ranges>

namespace ayotbi::project {

MissingPluginImpact missingPluginImpact(const Project& project, const std::set<Id>& missingInstances)
{
    MissingPluginImpact impact;
    if (missingInstances.empty()) return impact;

    std::map<Id, std::vector<std::pair<Id, Id>>> sidechainConsumers;
    std::map<Id, std::vector<Id>> auxiliaryBuses;
    std::map<Id, std::vector<std::optional<Id>>> destinations;
    std::deque<std::pair<Id, Id>> work;
    const auto mark = [&](const Id& track, const Id& instance) {
        if (impact.signalsByTrack[track].insert(instance).second)
            work.emplace_back(track, instance);
    };

    for (const auto& [id, route] : project.routes) {
        (void)id;
        if (route.instrumentOutput)
            auxiliaryBuses[route.instrumentOutput->pluginId].push_back(*route.destinationTrackId);
        else
            destinations[route.sourceTrackId].push_back(route.destinationTrackId);
    }

    const auto markProcessor = [&](const Id& owner, const Id& processor, const Id& missing) {
        mark(owner, missing);
        if (project.tracks.at(owner).muted) return;
        for (const auto& bus : auxiliaryBuses[processor])
            if (project.tracks.at(bus).enabled) mark(bus, missing);
    };
    for (const auto& [trackId, track] : project.tracks) {
        for (const auto& id : track.pluginChain) {
            const bool missing = missingInstances.contains(id);
            if (missing) impact.ownerByInstance.emplace(id, trackId);

            const auto& plugin = project.plugins.at(id);
            if (!track.enabled || track.frozen || plugin.bypassed) continue;
            if (missing) markProcessor(trackId, id, id);
            if (plugin.sidechainSource) sidechainConsumers[*plugin.sidechainSource].emplace_back(trackId, id);
        }
    }

    while (!work.empty()) {
        auto [track, instance] = std::move(work.front());
        work.pop_front();
        // A muted key can still feed an active sidechain.
        for (const auto& [consumer, processor] : sidechainConsumers[track])
            markProcessor(consumer, processor, instance);

        if (project.tracks.at(track).muted) continue;
        for (const auto& destination : destinations[track]) {
            if (!destination) impact.masterSignal.insert(instance);
            else if (project.tracks.at(*destination).enabled) mark(*destination, instance);
        }
    }
    return impact;
}

std::set<Id> missingRenderInputs(const Project& source, const std::set<Id>& missing, const std::optional<Id>& stem)
{
    if (missing.empty()) return {};
    Project graph;
    graph.tracks = source.tracks;
    graph.plugins = source.plugins;
    graph.routes = source.routes;
    if (stem) isolateRenderRouting(graph, *stem);
    const auto audible = routingAudibility(graph);
    std::erase_if(graph.routes, [&](const auto& entry) { return !audible.routes.contains(entry.first); });
    return missingPluginImpact(graph, missing).masterSignal;
}

std::set<Id> missingMixingStemInputs(const Project& source, const std::set<Id>& missing, const Id& track)
{
    if (missing.empty()) return {};

    Project graph;
    graph.tracks = source.tracks;
    graph.plugins = source.plugins;
    graph.routes = source.routes;
    auto dependencies = missingRenderInputs(isolateMixingStem(graph, track), missing);
    const auto& target = source.tracks.at(track);
    if (target.kind == TrackKind::midi && target.enabled && !target.muted && target.frozen) {
        // The cached output can play, but the dry MIDI stem needs a live instrument.
        for (const auto& id : target.pluginChain)
            if (missing.contains(id) && !source.plugins.at(id).bypassed) dependencies.insert(id);
    }
    return dependencies;
}

bool preservesMissingPlugins(const Project& original, const Project& edited, const std::set<Id>& missing)
{
    if (missing.empty()) return true;
    std::set<Id> owners;
    for (const auto& [trackId, track] : original.tracks) {
        if (std::ranges::none_of(track.pluginChain, [&](const auto& id) { return missing.contains(id); })) continue;
        const auto found = edited.tracks.find(trackId);
        if (found == edited.tracks.end() || found->second.pluginChain != track.pluginChain) return false;
        owners.insert(trackId);
    }
    for (const auto& id : missing) {
        const auto found = edited.plugins.find(id);
        if (found == edited.plugins.end() || found->second != original.plugins.at(id)) return false;
    }

    const auto deviceLane = [&](const auto& entry) {
        return entry.second.target == AutomationTarget::pluginParameter && missing.contains(entry.second.targetId);
    };
    const auto deviceRoute = [&](const auto& entry) {
        const auto& route = entry.second;
        return owners.contains(route.sourceTrackId) || (route.destinationTrackId && owners.contains(*route.destinationTrackId));
    };
    const auto detectorKeys = [&](const Project& project) {
        std::map<Id, Id> keys;
        for (const auto& [id, plugin] : project.plugins)
            if (plugin.sidechainSource && owners.contains(*plugin.sidechainSource)) keys.emplace(id, *plugin.sidechainSource);
        return keys;
    };
    return detectorKeys(original) == detectorKeys(edited)
        && std::ranges::equal(original.automation | std::views::filter(deviceLane), edited.automation | std::views::filter(deviceLane))
        && std::ranges::equal(original.routes | std::views::filter(deviceRoute), edited.routes | std::views::filter(deviceRoute));
}

Project availablePluginPlayback(const Project& original, const std::set<Id>& missingInstances)
{
    auto playback = original;
    for (auto& [trackId, track] : playback.tracks) {
        (void)trackId;
        const auto& chain = track.pluginChain;
        const bool lacksProcessor = std::ranges::any_of(chain, [&](const auto& id) {
            return missingInstances.contains(id) && !original.plugins.at(id).bypassed;
        });
        if (lacksProcessor && !track.frozen) track.enabled = false;
        std::erase_if(track.pluginChain, [&](const auto& id) { return missingInstances.contains(id); });
    }
    for (const auto& id : missingInstances) playback.plugins.erase(id);
    std::erase_if(playback.automation, [&](const auto& entry) {
        const auto& lane = entry.second;
        return lane.target == AutomationTarget::pluginParameter && missingInstances.contains(lane.targetId);
    });
    std::erase_if(playback.routes, [&](const auto& entry) {
        const auto& output = entry.second.instrumentOutput;
        return output && missingInstances.contains(output->pluginId);
    });
    return playback;
}

}
