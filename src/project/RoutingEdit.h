#pragma once
#include "Editor.h"

namespace ayotbi::project {
struct CreateBus { Id trackId, outputId; std::string name; };
struct SetRoute { Id routeId; Route route; PutMode mode = PutMode::replace; };
struct RemoveSend { Id routeId; };
struct RemoveTrack { Id trackId; };
using RoutingEdit = std::variant<CreateBus, SetRoute, RemoveSend, RemoveTrack>;
using RoutingEditResult = std::variant<Apply, ValidationIssues>;
struct RoutingAudibility { std::set<Id> tracks, routes; };
[[nodiscard]] RoutingEditResult planRoutingEdit(const Project&, const RoutingEdit&);
[[nodiscard]] RoutingAudibility routingAudibility(const Project&);
}
