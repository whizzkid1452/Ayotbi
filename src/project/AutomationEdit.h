#pragma once
#include "Editor.h"

namespace ayotbi::project {
struct AutomationAddress {
    AutomationTarget target = AutomationTarget::trackGain;
    Id targetId;
    std::string parameterId;
    bool operator==(const AutomationAddress&) const = default;
};
struct CreateAutomationLane { Id laneId; AutomationAddress address; std::map<Id, AutomationPoint> points = {}; };
struct PutAutomationPoint { Id laneId, pointId; AutomationPoint point; PutMode mode = PutMode::replace; };
struct EraseAutomationPoints { Id laneId; std::vector<Id> pointIds; };
struct ReplaceAutomationRange { Id laneId; Ticks begin, end; std::map<Id, AutomationPoint> points; };
struct EraseAutomationLane { Id laneId; };
using AutomationEdit = std::variant<CreateAutomationLane, PutAutomationPoint, EraseAutomationPoints, ReplaceAutomationRange, EraseAutomationLane>;
using AutomationEditResult = std::variant<Apply, ValidationIssues>;
struct AutomationTake {
    Id laneId;
    AutomationAddress address;
    Ticks begin, end;
    std::map<Id, AutomationPoint> points;
    Id lastPointId = {};
};
struct AutomationSample { Id pointId, holdPointId; Ticks position; double value = 0; };
[[nodiscard]] bool validAutomationValue(AutomationTarget, double);
[[nodiscard]] AutomationAddress automationAddress(const AutomationLane&);
[[nodiscard]] AutomationEditResult planAutomationEdit(const Project&, const AutomationEdit&);
[[nodiscard]] ValidationIssues recordAutomationSample(AutomationTake&, const AutomationSample&);
[[nodiscard]] AutomationEditResult planAutomationTake(const Project&, const AutomationTake&, const std::function<Id()>& boundaryId = {});
}
