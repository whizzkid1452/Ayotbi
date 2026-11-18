#include "project/AutomationEdit.h"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace ayotbi::project;
namespace {
int checks = 0;
void require(bool valid, const char* message) { ++checks; if (!valid) throw std::runtime_error(message); }
Project fixture()
{
    Project project; project.id = "song"; Track track; track.name = "Audio"; track.pluginChain = { "plugin" };
    project.tracks.emplace("track", track); project.trackOrder = { "track" }; Route route; route.sourceTrackId = "track"; project.routes.emplace("out", route);
    project.plugins.emplace("plugin", Plugin { PluginFormat::vst3, "gain", {}, { { "stable-gain", 0.5 } } });
    project.automation.emplace("lane", AutomationLane { AutomationTarget::trackGain, "track", {}, {
        { "a", { {}, -6 } }, { "b", { { 960 }, -12 } }, { "c", { { 1920 }, -3 } }, { "d", { { 2880 }, 0 } } } });
    require(validateProject(project).empty(), "Automation fixture invalid"); return project;
}
Apply plan(const Project& project, AutomationEdit operation)
{
    auto result = planAutomationEdit(project, operation); require(std::holds_alternative<Apply>(result), "Valid automation edit rejected"); return std::get<Apply>(std::move(result));
}
void reject(const Project& project, AutomationEdit operation, const char* code = nullptr)
{
    const auto result = planAutomationEdit(project, operation); const auto* errors = std::get_if<ValidationIssues>(&result);
    require(errors && !errors->empty(), "Invalid automation edit accepted"); if (code) require(errors->front().code == code, "Unexpected automation error");
}
void run()
{
    const auto original = fixture(); Editor editor(original, "generation"); int request = 0;
    const auto execute = [&](EditAction action) { require(editor.execute({ "r-" + std::to_string(++request), "generation", editor.snapshot().revision, std::move(action) }).accepted, "Automation transaction rejected"); };
    const auto undo = [&] { execute(Undo {}); require(*editor.snapshot().project == original, "Automation Undo lost stable IDs or values"); };
    execute(plan(original, PutAutomationPoint { "lane", "b", { { 1200 }, -18 } }));
    require(editor.snapshot().project->automation.at("lane").points.at("b").position.value == 1200 && editor.snapshot().project->automation.at("lane").points.at("b").value == -18, "Point edit changed identity");
    const auto moved = editor.snapshot().project; undo(); execute(Redo {}); require(*editor.snapshot().project == *moved, "Automation Redo changed IDs"); undo();
    execute(plan(original, PutAutomationPoint { "lane", "new", { { 480 }, -60 }, PutMode::create })); require(editor.snapshot().project->automation.at("lane").points.size() == 5, "Point creation failed"); undo();
    execute(plan(original, EraseAutomationPoints { "lane", { "a", "c" } })); require(editor.snapshot().project->automation.at("lane").points.size() == 2, "Group point deletion failed"); undo();
    execute(plan(original, ReplaceAutomationRange { "lane", { 960 }, { 1920 }, { { "x", { { 960 }, -20 } }, { "y", { { 1920 }, -10 } } } }));
    const auto points = editor.snapshot().project->automation.at("lane").points;
    require(!points.contains("b") && !points.contains("c") && points.at("a") == original.automation.at("lane").points.at("a") && points.at("d") == original.automation.at("lane").points.at("d"), "Range replacement changed outside points or excluded endpoints"); undo();
    execute(plan(original, ReplaceAutomationRange { "lane", {}, { 2880 }, {} })); require(editor.snapshot().project->automation.at("lane").points.empty(), "Range clearing failed"); undo();
    execute(plan(original, EraseAutomationLane { "lane" })); require(editor.snapshot().project->automation.empty(), "Lane deletion failed"); undo();
    execute(plan(original, CreateAutomationLane { "pan", { AutomationTarget::trackPan, "track", {} }, { { "pan-point", { { 480 }, 0.003 } } } }));
    require(editor.snapshot().project->automation.at("pan").points.at("pan-point").value == 0.003, "Pan value precision lost"); undo();
    execute(plan(original, CreateAutomationLane { "parameter", { AutomationTarget::pluginParameter, "plugin", "stable-gain" }, { { "plugin-point", { {}, 0.25 } } } }));
    require(editor.snapshot().project->automation.at("parameter").parameterId == "stable-gain", "Stable plugin parameter ID lost"); undo();
    reject(original, CreateAutomationLane { "second", { AutomationTarget::trackGain, "track", {} } }, "duplicate_automation");
    reject(original, CreateAutomationLane { "invalid id", { AutomationTarget::trackPan, "track", {} } }, "invalid_id");
    reject(original, CreateAutomationLane { "second", { AutomationTarget::pluginParameter, "plugin", "0" } }, "missing_parameter");
    reject(original, PutAutomationPoint { "absent", "new", { {}, -6 }, PutMode::create }, "missing_automation");
    reject(original, PutAutomationPoint { "lane", "a", { {}, -6 }, PutMode::create }, "point_identity");
    reject(original, PutAutomationPoint { "lane", "absent", { {}, -6 } }, "point_identity");
    reject(original, PutAutomationPoint { "lane", "a", { { 960 }, -6 } }, "invalid_automation_position");
    reject(original, PutAutomationPoint { "lane", "a", { { -1 }, -6 } }, "invalid_automation_position");
    for (double value : { -60.1, 6.1, std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN() }) reject(original, PutAutomationPoint { "lane", "a", { {}, value } }, "automation_value");
    reject(original, EraseAutomationPoints { "lane", {} }, "missing_points"); reject(original, EraseAutomationPoints { "lane", { "b", "b" } }, "missing_points");
    reject(original, ReplaceAutomationRange { "lane", { 1000 }, { 900 }, {} }, "automation_range");
    reject(original, ReplaceAutomationRange { "lane", { 960 }, { 1920 }, { { "a", { { 1000 }, 0 } } } }, "point_identity");
    reject(original, ReplaceAutomationRange { "lane", { 960 }, { 1920 }, { { "new", { { 2000 }, 0 } } } }, "automation_range");
    reject(original, CreateAutomationLane { "pan", { AutomationTarget::trackPan, "track", {} }, { { "p", { {}, 1.001 } } } }, "automation_value");
    reject(original, CreateAutomationLane { "parameter", { AutomationTarget::pluginParameter, "plugin", "stable-gain" }, { { "p", { {}, -0.001 } } } }, "automation_value");
    AutomationTake take { "lane", { AutomationTarget::trackGain, "track", {} }, { 960 }, { 960 }, {} };
    require(!recordAutomationSample(take, { "gap", "held-gap", { 1000 }, -9 }).empty() && take.points.empty(), "Recording skipped its initial anchor");
    require(recordAutomationSample(take, { "record-a", "held-a", { 960 }, -9 }).empty(), "First recorded value rejected");
    require(recordAutomationSample(take, { "unused", "held-unused", { 960 }, -10 }).empty() && take.points.size() == 1 && take.points.at("record-a").value == -10, "Same tick recording changed ID or duplicated point");
    require(recordAutomationSample(take, { "record-b", "held-b", { 1440 }, -20 }).empty() && recordAutomationSample(take, { "record-c", "held-c", { 1920 }, -15 }).empty(), "Forward recording failed");
    require(take.points.at("held-b") == AutomationPoint { { 1439 }, -10 } && take.points.at("held-c") == AutomationPoint { { 1919 }, -20 }, "Held recording intervals became interpolation ramps");
    const auto recorded = take.points;
    require(!recordAutomationSample(take, { "back", "held-back", { 1200 }, -5 }).empty() && take.points == recorded && take.end.value == 1920, "Backward position damaged recorded data");
    require(!recordAutomationSample(take, { "invalid id", "held-invalid", { 2200 }, -5 }).empty() && !recordAutomationSample(take, { "record-b", "held-duplicate", { 2200 }, -5 }).empty(), "Invalid/duplicate recording ID accepted");
    auto takePlan = planAutomationTake(original, take); require(std::holds_alternative<Apply>(takePlan), "Completed take rejected"); execute(std::get<Apply>(std::move(takePlan)));
    require(editor.snapshot().project->automation.at("lane").points.at("a") == original.automation.at("lane").points.at("a") && editor.snapshot().project->automation.at("lane").points.at("record-b").value == -20, "Take did not preserve outside IDs"); undo();
    int boundary = 0;
    auto touched = planAutomationTake(original, take, [&] { return "guard-" + std::to_string(++boundary); });
    require(std::holds_alternative<Apply>(touched), "Touch boundary planning failed");
    execute(std::get<Apply>(std::move(touched)));
    const auto& guarded = editor.snapshot().project->automation.at("lane").points;
    require(guarded.at("guard-1").position == Ticks { 959 } && guarded.at("guard-2").position == Ticks { 1921 }
        && std::abs(guarded.at("guard-1").value - (-6.0 - 6.0 * 959.0 / 960.0)) < 0.0001
        && std::abs(guarded.at("guard-2").value - (-3.0 + 3.0 / 960.0)) < 0.0001,
        "Touch did not meet the previous curve just outside the gesture");
    undo();
    take.laneId = "new-pan"; take.address.target = AutomationTarget::trackPan; take.points = { { "pan-a", { { 960 }, -1 } }, { "pan-b", { { 1920 }, 1 } } };
    auto newTake = planAutomationTake(original, take); require(std::holds_alternative<Apply>(newTake), "New lane recording rejected"); execute(std::get<Apply>(std::move(newTake))); undo();
    take.laneId = "lane"; require(std::holds_alternative<ValidationIssues>(planAutomationTake(original, take)), "Changed recording target accepted");
    take.points.clear(); require(std::holds_alternative<ValidationIssues>(planAutomationTake(original, take)), "Empty take accepted");
}
}
int main()
{
    try { run(); std::cout << checks << " automation edit checks passed\n"; return 0; }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
