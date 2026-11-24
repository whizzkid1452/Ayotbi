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

}
