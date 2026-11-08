#include "LatencyPlan.h"
#include <algorithm>
#include <limits>

namespace ayotbi::project {
LatencyPlanResult planLatency(const Project& project, const PluginLatencySamples& plugins)
{
    const auto issues = validateProject(project); if (!issues.empty()) return issues;
    LatencyPlan plan;
    std::map<Id, std::size_t> indegree;
    std::map<Id, std::vector<Id>> outgoing;
    for (const auto& [id, track] : project.tracks) {
        auto& latency = plan.tracks[id]; indegree[id] = 0;
        for (const auto& plugin : track.pluginChain) {
            const auto found = plugins.find(plugin);
            if (found == plugins.end() || found->second < 0) return ValidationIssues { { "plugins/" + plugin, "invalid_plugin_latency", "플러그인의 지연 보고값이 없거나 음수입니다." } };
            latency.processingSamples += found->second;
            if (latency.processingSamples > std::numeric_limits<int>::max()) return ValidationIssues { { "tracks/" + id, "latency_overflow", "트랙 지연이 엔진의 샘플 범위를 넘었습니다." } };
        }
    }
    for (const auto& [id, route] : project.routes) { outgoing[route.sourceTrackId].push_back(id); if (route.destinationTrackId) ++indegree[*route.destinationTrackId]; }
    std::vector<Id> ready;
    for (const auto& [id, count] : indegree) if (!count) ready.push_back(id);
    for (std::size_t index = 0; index < ready.size(); ++index) {
        const auto& id = ready[index]; auto& latency = plan.tracks.at(id); latency.accumulatedSamples += latency.processingSamples;
        if (latency.accumulatedSamples > std::numeric_limits<int>::max()) return ValidationIssues { { "tracks/" + id, "latency_overflow", "출력 경로 지연이 엔진의 샘플 범위를 넘었습니다." } };
        for (const auto& routeId : outgoing[id]) {
            const auto& route = project.routes.at(routeId);
            if (route.destinationTrackId) {
                auto& destination = plan.tracks.at(*route.destinationTrackId);
                destination.accumulatedSamples = std::max(destination.accumulatedSamples, latency.accumulatedSamples);
                if (--indegree[*route.destinationTrackId] == 0) ready.push_back(*route.destinationTrackId);
            } else plan.masterSamples = std::max(plan.masterSamples, latency.accumulatedSamples);
        }
    }
    for (const auto& [id, route] : project.routes) {
        const auto source = plan.tracks.at(route.sourceTrackId).accumulatedSamples;
        const auto arrival = route.destinationTrackId
            ? plan.tracks.at(*route.destinationTrackId).accumulatedSamples - plan.tracks.at(*route.destinationTrackId).processingSamples : plan.masterSamples;
        plan.routeCompensationSamples.emplace(id, arrival - source);
    }
    return plan;
}
}
