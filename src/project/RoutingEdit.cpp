#include "RoutingEdit.h"
#include <algorithm>
#include <cmath>
#include <type_traits>

namespace ayotbi::project {
namespace {
RoutingEditResult failure(const char* code, const char* message)
{
    return ValidationIssues { { "routes", code, message } };
}
}

RoutingEditResult planRoutingEdit(const Project& project, const RoutingEdit& edit)
{
    Apply apply;
    auto candidate = project;
    auto result = std::visit([&](const auto& operation) -> RoutingEditResult {
        using Operation = std::decay_t<decltype(operation)>;
        if constexpr (std::is_same_v<Operation, CreateBus>) {
            if (operation.name.empty()) return failure("missing_name", "버스 이름을 입력해주세요.");
            Track bus; bus.name = operation.name; bus.kind = TrackKind::bus;
            Route output; output.sourceTrackId = operation.trackId;
            if (!candidate.tracks.emplace(operation.trackId, bus).second || !candidate.routes.emplace(operation.outputId, output).second)
                return failure("duplicate_id", "버스와 출력에는 새로운 ID가 필요합니다.");
            candidate.trackOrder.push_back(operation.trackId);
            apply.commands = { Put<Track> { operation.trackId, bus }, Put<Route> { operation.outputId, output }, SetTrackOrder { candidate.trackOrder } };
        } else if constexpr (std::is_same_v<Operation, SetRoute>) {
            if (!std::isfinite(operation.route.gainDb) || operation.route.gainDb < -60 || operation.route.gainDb > 6)
                return failure("route_gain_range", "연결 게인은 -60~+6 dB로 입력해주세요.");
            const bool exists = candidate.routes.contains(operation.routeId);
            if (exists != (operation.mode == PutMode::replace)) return failure("route_identity", "수정할 연결이 없거나 새 연결 ID가 중복됩니다.");
            if (exists && (candidate.routes.at(operation.routeId).sourceTrackId != operation.route.sourceTrackId
                || candidate.routes.at(operation.routeId).kind != operation.route.kind
                || candidate.routes.at(operation.routeId).instrumentOutput != operation.route.instrumentOutput))
                return failure("route_identity", "연결의 원본 트랙과 종류는 바꿀 수 없습니다.");
            candidate.routes.insert_or_assign(operation.routeId, operation.route);
            if (operation.route.instrumentOutput)
                candidate.schemaVersion = std::max(candidate.schemaVersion, instrumentOutputProjectSchema);
            apply.commands = { Put<Route> { operation.routeId, operation.route, operation.mode } };
        } else if constexpr (std::is_same_v<Operation, RemoveSend>) {
            const auto route = candidate.routes.find(operation.routeId);
            if (route == candidate.routes.end() || route->second.kind == RouteKind::output)
                return failure("missing_send", "삭제할 센드를 선택해주세요. 출력 연결은 삭제할 수 없습니다.");
            candidate.routes.erase(route); apply.commands = { Erase<Route> { operation.routeId } };
        } else {
            const auto found = candidate.tracks.find(operation.trackId);
            if (found == candidate.tracks.end()) return failure("missing_track", "삭제할 트랙을 선택해주세요.");
            const std::set<Id> plugins(found->second.pluginChain.begin(), found->second.pluginChain.end());
            for (auto it = candidate.audioClips.begin(); it != candidate.audioClips.end();)
                if (it->second.trackId == operation.trackId) { apply.commands.push_back(Erase<AudioClip> { it->first }); it = candidate.audioClips.erase(it); } else ++it;
            for (auto it = candidate.midiClips.begin(); it != candidate.midiClips.end();)
                if (it->second.trackId == operation.trackId) { apply.commands.push_back(Erase<MidiClip> { it->first }); it = candidate.midiClips.erase(it); } else ++it;
            for (auto group = candidate.takeGroups.begin(); group != candidate.takeGroups.end();) {
                if (group->second.trackId == operation.trackId) {
                    apply.commands.emplace_back(Erase<TakeGroup> { group->first });
                    group = candidate.takeGroups.erase(group);
                } else {
                    ++group;
                }
            }
            for (auto& [id, plugin] : candidate.plugins) {
                if (!plugins.contains(id) && plugin.sidechainSource == operation.trackId) {
                    plugin.sidechainSource.reset();
                    apply.commands.emplace_back(Put<Plugin> { id, plugin, PutMode::replace });
                }
            }
            for (const auto& id : plugins) { candidate.plugins.erase(id); apply.commands.push_back(Erase<Plugin> { id }); }
            for (auto it = candidate.automation.begin(); it != candidate.automation.end();)
                if ((it->second.target == AutomationTarget::pluginParameter && plugins.contains(it->second.targetId))
                    || (it->second.target != AutomationTarget::pluginParameter && it->second.targetId == operation.trackId)) {
                    apply.commands.push_back(Erase<AutomationLane> { it->first }); it = candidate.automation.erase(it);
                } else ++it;
            for (auto it = candidate.routes.begin(); it != candidate.routes.end();) {
                if (it->second.sourceTrackId == operation.trackId || (it->second.destinationTrackId == operation.trackId && it->second.kind != RouteKind::output)) {
                    apply.commands.push_back(Erase<Route> { it->first }); it = candidate.routes.erase(it);
                } else {
                    if (it->second.destinationTrackId == operation.trackId) {
                        it->second.destinationTrackId.reset(); apply.commands.push_back(Put<Route> { it->first, it->second, PutMode::replace });
                    }
                    ++it;
                }
            }
            candidate.tracks.erase(operation.trackId); std::erase(candidate.trackOrder, operation.trackId);
            apply.commands.push_back(Erase<Track> { operation.trackId }); apply.commands.push_back(SetTrackOrder { candidate.trackOrder });
        }
        return apply;
    }, edit);
    if (std::holds_alternative<ValidationIssues>(result)) return result;
    const auto errors = validateProject(candidate);
    if (!errors.empty()) return errors;
    return apply;
}

RoutingAudibility routingAudibility(const Project& project)
{
    RoutingAudibility result;
    std::set<Id> upstream, downstream;
    for (const auto& [id, track] : project.tracks) if (track.enabled && track.solo) { upstream.insert(id); downstream.insert(id); }
    if (upstream.empty()) {
        for (const auto& [id, track] : project.tracks) { (void)track; result.tracks.insert(id); }
        for (const auto& [id, route] : project.routes) { (void)route; result.routes.insert(id); }
    } else {
        std::map<Id, std::vector<Id>> incoming, outgoing;
        for (const auto& [id, route] : project.routes) {
            outgoing[route.sourceTrackId].push_back(id);
            if (route.destinationTrackId) incoming[*route.destinationTrackId].push_back(id);
        }
        std::vector<Id> queue(upstream.begin(), upstream.end());
        for (std::size_t index = 0; index < queue.size(); ++index)
            for (const auto& id : incoming[queue[index]]) {
                const auto& route = project.routes.at(id); result.routes.insert(id);
                if (upstream.insert(route.sourceTrackId).second) queue.push_back(route.sourceTrackId);
            }
        queue.assign(downstream.begin(), downstream.end());
        for (std::size_t index = 0; index < queue.size(); ++index)
            for (const auto& id : outgoing[queue[index]]) {
                const auto& route = project.routes.at(id); result.routes.insert(id);
                if (route.destinationTrackId && downstream.insert(*route.destinationTrackId).second) queue.push_back(*route.destinationTrackId);
            }
        result.tracks = std::move(upstream); result.tracks.insert(downstream.begin(), downstream.end());
    }
    for (const auto& [id, track] : project.tracks)
        if (!track.enabled || track.muted) result.tracks.erase(id);
    for (auto it = result.routes.begin(); it != result.routes.end();)
        if (!result.tracks.contains(project.routes.at(*it).sourceTrackId)) it = result.routes.erase(it); else ++it;
    // A key track can feed detection while its own output is outside the solo path.
    // Only its incoming routes are required to reconstruct its sidechain signal.
    std::map<Id, std::vector<Id>> keyInputs;
    for (const auto& [id, route] : project.routes)
        if (route.destinationTrackId) keyInputs[*route.destinationTrackId].push_back(id);
    std::vector<Id> keyQueue(result.tracks.begin(), result.tracks.end());
    std::set<Id> visited(result.tracks);
    const auto addKeyTrack = [&](const Id& id) {
        if (project.tracks.at(id).enabled && visited.insert(id).second) keyQueue.push_back(id);
    };
    for (std::size_t index = 0; index < keyQueue.size(); ++index) {
        const auto& track = project.tracks.at(keyQueue[index]);
        if (!track.frozen) {
            for (const auto& id : track.pluginChain) {
                const auto& plugin = project.plugins.at(id);
                if (!plugin.bypassed && plugin.sidechainSource) addKeyTrack(*plugin.sidechainSource);
            }
        }
        if (result.tracks.contains(keyQueue[index])) continue;

        for (const auto& id : keyInputs[keyQueue[index]]) {
            const auto& source = project.routes.at(id).sourceTrackId;
            if (!project.tracks.at(source).enabled || project.tracks.at(source).muted) continue;

            result.routes.insert(id);
            addKeyTrack(source);
        }
    }
    return result;
}
}
