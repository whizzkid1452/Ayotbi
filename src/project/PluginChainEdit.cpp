#include "PluginChainEdit.h"

#include <algorithm>
#include <iterator>

namespace ayotbi::project {
namespace {

ValidationIssues failure(const Id& pluginId, const char* code, const char* message)
{
    return { { "plugins/" + pluginId, code, message } };
}

}

std::optional<Id> adjacentPlugin(const Track& track, const Id& pluginId, PluginChainDirection direction)
{
    const auto& chain = track.pluginChain;
    const auto selected = std::find(chain.begin(), chain.end(), pluginId);
    if (selected == chain.end()) return std::nullopt;

    if (direction == PluginChainDirection::earlier)
        return selected == chain.begin() ? std::nullopt : std::optional(*std::prev(selected));

    const auto next = std::next(selected);
    return next == chain.end() ? std::nullopt : std::optional(*next);
}

PluginChainPlan planPluginChainEdit(const Project& project, const Id& trackId, const Id& pluginId, const PluginChainEdit& edit)
{
    const auto owner = project.tracks.find(trackId);
    if (owner == project.tracks.end() || !project.plugins.contains(pluginId))
        return failure(pluginId, "missing_plugin", "편집할 트랙의 플러그인을 선택해주세요.");

    auto track = owner->second;
    auto& chain = track.pluginChain;
    const auto selected = std::find(chain.begin(), chain.end(), pluginId);
    if (selected == chain.end())
        return failure(pluginId, "missing_plugin_owner", "플러그인이 선택한 트랙에 없습니다.");

    if (const auto* move = std::get_if<MovePluginInChain>(&edit)) {
        const auto adjacent = adjacentPlugin(track, pluginId, move->direction);
        if (!adjacent) return failure(pluginId, "plugin_chain_boundary", "플러그인을 이 방향으로 더 옮길 수 없습니다.");

        std::iter_swap(selected, std::find(chain.begin(), chain.end(), *adjacent));
        return Apply { { Put<Track> { trackId, std::move(track), PutMode::replace } } };
    }

    Apply result;
    if (const auto* replacement = std::get_if<ReplacePluginInChain>(&edit)) {
        if (replacement->id.empty() || project.plugins.contains(replacement->id))
            return failure(pluginId, "replacement_plugin_id", "교체할 플러그인에는 새 ID가 필요합니다.");

        *selected = replacement->id;
        result.commands.push_back(Put<Plugin> { replacement->id, replacement->plugin });
    } else {
        chain.erase(selected);
    }

    result.commands.push_back(Put<Track> { trackId, std::move(track), PutMode::replace });
    for (const auto& [id, lane] : project.automation) {
        if (lane.target == AutomationTarget::pluginParameter && lane.targetId == pluginId)
            result.commands.push_back(Erase<AutomationLane> { id });
    }
    for (const auto& [id, route] : project.routes)
        if (route.instrumentOutput && route.instrumentOutput->pluginId == pluginId)
            result.commands.push_back(Erase<Route> { id });

    result.commands.push_back(Erase<Plugin> { pluginId });
    return result;
}

}
