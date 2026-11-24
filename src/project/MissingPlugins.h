#pragma once

#include "Project.h"

#include <set>

namespace ayotbi::project {

struct MissingPluginImpact {
    std::map<Id, Id> ownerByInstance;
    std::map<Id, std::set<Id>> signalsByTrack;
    std::set<Id> masterSignal;
};

// Trace the project wiring before a temporary solo selection, retaining ownership even for bypassed or frozen processors.
[[nodiscard]] MissingPluginImpact missingPluginImpact(const Project&, const std::set<Id>& missingInstances);

// A selected stem uses its normal buses, sends, sidechains and master processing.
[[nodiscard]] std::set<Id> missingRenderInputs(const Project&, const std::set<Id>& missingInstances,
    const std::optional<Id>& stem = {});
[[nodiscard]] std::set<Id> missingMixingStemInputs(const Project&, const std::set<Id>& missingInstances, const Id& track);

[[nodiscard]] bool preservesMissingPlugins(const Project& original, const Project& edited, const std::set<Id>& missingInstances);

// Construct the local playback graph. Only the original project is persisted.
[[nodiscard]] Project availablePluginPlayback(const Project&, const std::set<Id>& missingInstances);

}
