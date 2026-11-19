#include "AutomationEdit.h"
#include "AudioClipEdit.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <type_traits>

namespace ayotbi::project {
namespace {
ValidationIssues failure(const char* code, const char* message) { return { { "automation", code, message } }; }
double automationRestValue(const Project& project, const AutomationAddress& address)
{
    if (address.target == AutomationTarget::pluginParameter) {
        const auto& plugin = project.plugins.at(address.targetId);
        const auto override = plugin.parameterOverrides.find(address.parameterId);
        return override == plugin.parameterOverrides.end() ? plugin.parameters.at(address.parameterId) : override->second;
    }
    const auto& track = project.tracks.at(address.targetId);
    return address.target == AutomationTarget::trackGain ? track.gainDb : track.pan;
}

AutomationPoint previousCurveAt(const AutomationLane* lane, Ticks position, double fallback)
{
    if (!lane || lane->points.empty()) return { position, fallback };

    const AutomationPoint* before = nullptr;
    const AutomationPoint* after = nullptr;
    for (const auto& [id, point] : lane->points) {
        (void)id;
        if (point.position <= position && (!before || point.position > before->position)) before = &point;
        if (point.position >= position && (!after || point.position < after->position)) after = &point;
    }
    if (!before) return { position, after->value };
    if (!after || before == after) return { position, before->value };

    const auto relative = static_cast<double>(position.value - before->position.value)
        / static_cast<double>(after->position.value - before->position.value);
    return { position, std::lerp(before->value, after->value, relative) };
}

}
bool validAutomationValue(AutomationTarget target, double value)
{
    if (!std::isfinite(value)) return false;
    switch (target) {
        case AutomationTarget::trackGain: return value >= -60 && value <= 6;
        case AutomationTarget::trackPan: return value >= -1 && value <= 1;
        case AutomationTarget::pluginParameter: return value >= 0 && value <= 1;
    }
    return false;
}
AutomationAddress automationAddress(const AutomationLane& lane) { return { lane.target, lane.targetId, lane.parameterId }; }

AutomationEditResult planAutomationEdit(const Project& project, const AutomationEdit& edit)
{
    auto candidate = project; Apply apply;
    const auto planned = std::visit([&](const auto& operation) -> AutomationEditResult {
        using Operation = std::decay_t<decltype(operation)>;
        if constexpr (std::is_same_v<Operation, CreateAutomationLane>) {
            const auto& address = operation.address;
            AutomationLane lane { address.target, address.targetId, address.parameterId, operation.points };
            if (!candidate.automation.emplace(operation.laneId, lane).second) return failure("duplicate_id", "새 레인 ID가 중복됩니다.");
            apply.commands.push_back(Put<AutomationLane> { operation.laneId, lane });
        } else {
            const auto found = candidate.automation.find(operation.laneId);
            if (found == candidate.automation.end()) return failure("missing_automation", "편집할 오토메이션 레인이 없습니다.");
            auto& lane = found->second;
            if constexpr (std::is_same_v<Operation, EraseAutomationLane>) {
                candidate.automation.erase(found);
                apply.commands.push_back(Erase<AutomationLane> { operation.laneId });
            } else {
                if constexpr (std::is_same_v<Operation, PutAutomationPoint>) {
                    if (lane.points.contains(operation.pointId) != (operation.mode == PutMode::replace)) return failure("point_identity", "수정할 포인트가 없거나 새 ID가 중복됩니다.");
                    lane.points.insert_or_assign(operation.pointId, operation.point);
                } else if constexpr (std::is_same_v<Operation, EraseAutomationPoints>) {
                    if (operation.pointIds.empty()) return failure("missing_points", "삭제할 포인트를 선택해주세요.");
                    std::set<Id> selected;
                    for (const auto& id : operation.pointIds) {
                        if (!lane.points.contains(id) || !selected.insert(id).second) return failure("missing_points", "선택한 포인트가 없거나 중복됩니다.");
                        lane.points.erase(id);
                    }
                } else {
                    if (operation.begin.value < 0 || operation.end.value < operation.begin.value) return failure("automation_range", "교체 범위의 시작과 끝을 확인해주세요.");
                    std::erase_if(lane.points, [&](const auto& entry) { return entry.second.position >= operation.begin && entry.second.position <= operation.end; });
                    for (const auto& [id, point] : operation.points) {
                        if (point.position < operation.begin || point.position > operation.end) return failure("automation_range", "새 포인트는 교체 범위 안에 있어야 합니다.");
                        if (!lane.points.emplace(id, point).second) return failure("point_identity", "범위 밖 포인트의 ID를 덮어쓸 수 없습니다.");
                    }
                }
                apply.commands.push_back(Put<AutomationLane> { operation.laneId, lane, PutMode::replace });
            }
        }
        return apply;
    }, edit);
    if (const auto* errors = std::get_if<ValidationIssues>(&planned)) return *errors;
    for (const auto& [id, lane] : candidate.automation) for (const auto& [pointId, point] : lane.points) {
        (void)id; (void)pointId;
        if (!validAutomationValue(lane.target, point.value)) return failure("automation_value", "오토메이션 값이 대상의 지원 범위를 벗어났습니다.");
    }
    const auto errors = validateProject(candidate); if (!errors.empty()) return errors;
    return apply;
}

ValidationIssues recordAutomationSample(AutomationTake& take, const AutomationSample& sample)
{
    const auto& [pointId, holdId, position, value] = sample;
    if (!isObjectId(pointId) || !isObjectId(holdId) || pointId == holdId || !validAutomationValue(take.address.target, value)
        || take.begin.value < 0 || take.end < take.begin || position.value < 0 || position < take.begin
        || (take.points.empty() && position != take.begin) || (!take.points.empty() && position < take.end))
        return failure("automation_sample", "기록 위치·값·ID가 유효하지 않거나 재생 위치가 뒤로 이동했습니다.");
    const auto last = take.points.find(take.lastPointId);
    if (!take.points.empty() && (last == take.points.end() || last->second.position != take.end))
        return failure("automation_take_state", "기록의 마지막 포인트와 범위가 일치하지 않습니다.");
    if (last != take.points.end() && position == take.end) { last->second.value = value; return {}; }
    const bool held = last != take.points.end() && last->second.value != value && position.value - take.end.value > 1;
    if (take.points.contains(pointId) || (held && take.points.contains(holdId))) return failure("duplicate_id", "기록 포인트 ID가 중복됩니다.");
    // A sparse GUI event stream represents a held value until the next event.
    // Put its final held value one tick before the change, rather than turning
    // the entire idle interval into an unintended interpolation ramp.
    if (held) take.points.emplace(holdId, AutomationPoint { { position.value - 1 }, last->second.value });
    take.points.emplace(pointId, AutomationPoint { position, value }); take.lastPointId = pointId;
    take.end = position; return {};
}
AutomationEditResult planAutomationTake(const Project& project, const AutomationTake& take, const std::function<Id()>& boundaryId)
{
    if (take.points.empty() || take.begin.value < 0 || take.end < take.begin)
        return failure("empty_automation_take", "기록한 포인트와 범위를 확인해주세요.");

    for (const auto& [id, point] : take.points) {
        (void)id;
        if (point.position < take.begin || point.position > take.end)
            return failure("automation_range", "기록 포인트가 범위를 벗어났습니다.");
    }

    const auto lane = project.automation.find(take.laneId);
    const auto* previous = lane == project.automation.end() ? nullptr : &lane->second;
    if (previous && automationAddress(*previous) != take.address)
        return failure("automation_target_changed", "기록한 레인의 대상이 바뀌었습니다.");

    const auto make = [&](Ticks begin, Ticks end, auto points) {
        return previous ? planAutomationEdit(project, ReplaceAutomationRange { take.laneId, begin, end, std::move(points) })
                        : planAutomationEdit(project, CreateAutomationLane { take.laneId, take.address, std::move(points) });
    };
    if (!boundaryId) return make(take.begin, take.end, take.points);

    auto plan = make(take.begin, take.end, take.points);
    if (std::holds_alternative<ValidationIssues>(plan)) return plan;

    auto points = take.points;
    auto begin = take.begin;
    auto end = take.end;
    const auto fallback = automationRestValue(project, take.address);
    const auto boundary = [&](Ticks position) {
        if (previous) {
            const auto found = std::ranges::find_if(previous->points, [&](const auto& entry) {
                return entry.second.position == position;
            });
            if (found != previous->points.end()) return points.emplace(found->first, found->second).second;
        }
        return points.emplace(boundaryId(), previousCurveAt(previous, position, fallback)).second;
    };
    if (begin.value > 0 && !boundary({ --begin.value }))
        return failure("duplicate_id", "기록 경계의 포인트 ID가 중복됩니다.");
    if (end.value < std::numeric_limits<std::int64_t>::max() && secondsAtTicks(project, { end.value + 1 }) <= 86400
        && !boundary({ ++end.value }))
        return failure("duplicate_id", "기록 경계의 포인트 ID가 중복됩니다.");

    return make(begin, end, std::move(points));
}

}
