#pragma once
#include "Project.h"

namespace ayotbi::project {
struct TrackLatency { std::int64_t processingSamples = 0, accumulatedSamples = 0; };
struct LatencyPlan {
    std::map<Id, TrackLatency> tracks;
    std::map<Id, std::int64_t> routeCompensationSamples;
    std::int64_t masterSamples = 0;
};
using PluginLatencySamples = std::map<Id, int>;
using LatencyPlanResult = std::variant<LatencyPlan, ValidationIssues>;
[[nodiscard]] LatencyPlanResult planLatency(const Project&, const PluginLatencySamples&);
}
