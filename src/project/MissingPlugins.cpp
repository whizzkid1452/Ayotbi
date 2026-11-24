#include "MissingPlugins.h"

#include <deque>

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

}
