#pragma once

#include "Editor.h"

namespace ayotbi::project {

enum class PluginChainDirection { earlier, later };
struct MovePluginInChain { PluginChainDirection direction; };
struct RemovePluginFromChain {};
struct ReplacePluginInChain { Id id; Plugin plugin; };

using PluginChainEdit = std::variant<MovePluginInChain, RemovePluginFromChain, ReplacePluginInChain>;
using PluginChainPlan = std::variant<Apply, ValidationIssues>;

[[nodiscard]] std::optional<Id> adjacentPlugin(const Track&, const Id&, PluginChainDirection);
[[nodiscard]] PluginChainPlan planPluginChainEdit(const Project&, const Id& trackId, const Id& pluginId, const PluginChainEdit&);

}
