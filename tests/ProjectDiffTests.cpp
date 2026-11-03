#include "project/ProjectDiff.h"

#include <algorithm>
#include <iostream>
#include <stdexcept>

using namespace ayotbi::project;
namespace {
int checks = 0;
void require(bool condition, const char* message)
{
    ++checks;
    if (!condition) throw std::runtime_error(message);
}
Project fixture()
{
    Project p; p.id = "song"; p.name = "곡";
    p.tracks.emplace("a", Track { "A", TrackKind::audio, 0, 0, false, false, { "fx" } });
    p.tracks.emplace("b", Track { "B" });
    p.trackOrder = { "a", "b" };
    p.routes.emplace("out-a", Route { "a" }); p.routes.emplace("out-b", Route { "b" });
    p.plugins.emplace("fx", Plugin { PluginFormat::vst3, "gain", std::string(64, 'a'), { { "gain/~", 0.5 }, { "pan", 0.5 } } });
    return p;
}
void expectConflict(const ProjectMergeResult& result, const std::string& reason, const std::string& path)
{
    require(!result.project, "Conflicted merge must not return a partial project");
    require(std::any_of(result.conflicts.begin(), result.conflicts.end(), [&](const auto& c) { return c.reason == reason && c.path == path; }), "Expected structured conflict");
}
void testDiff()
{
    const auto base = fixture();
    auto changed = base;
    changed.tracks.at("a").gainDb = -3;
    changed.plugins.at("fx").parameters.at("gain/~") = 0.75;
    const auto changes = std::get<std::vector<Difference>>(diffProjects(base, changed));
    require(changes.size() == 2, "Diff reports only changed properties");
    require(changes[0].path == "/plugins/fx/parameters/gain~1~0", "JSON Pointer escapes arbitrary parameter names");
    require(changes[1].path == "/tracks/a/gainDb" && changes[1].beforeJson == "0.0" && changes[1].afterJson == "-3.0", "Diff contains typed values");
    require(std::get<std::vector<Difference>>(diffProjects(base, base)).empty(), "Identical projects have no changes");
    auto wrong = changed; wrong.id = "other";
    require(std::holds_alternative<ValidationIssues>(diffProjects(base, wrong)), "Cross-project diff is rejected");
    auto invalid = base; invalid.trackOrder.clear();
    require(std::holds_alternative<ValidationIssues>(diffProjects(base, invalid)), "Invalid input is rejected");
    changed = base; changed.plugins.at("fx").stateHash.reset();
    const auto nullChange = std::get<std::vector<Difference>>(diffProjects(base, changed)).front();
    require(nullChange.afterJson == "null", "Explicit null differs from absent data");
}
void testIndependentChanges()
{
    const auto base = fixture(); auto left = base, right = base;
    left.tracks.at("a").gainDb = -3; right.tracks.at("b").pan = 0.25;
    auto merged = mergeProjects(base, left, right);
    require(merged.project && merged.conflicts.empty() && merged.issues.empty(), "Different tracks merge");
    require(merged.project->tracks.at("a").gainDb == -3 && merged.project->tracks.at("b").pan == 0.25, "Both edits are preserved");
    const auto reverse = mergeProjects(base, right, left);
    require(reverse.project == merged.project, "Independent merge is symmetric");
    right = base; right.tracks.at("a").pan = -0.5;
    merged = mergeProjects(base, left, right);
    require(merged.project && merged.project->tracks.at("a").gainDb == -3 && merged.project->tracks.at("a").pan == -0.5, "Different properties on one track merge");
    require(mergeProjects(base, left, left).project == left, "Identical branch edits merge once");
    require(mergeProjects(base, base, right).project == right, "Unchanged left accepts right");
    require(mergeProjects(base, left, base).project == left, "Unchanged right accepts left");
    left = base; right = base;
    left.patterns.emplace("p-left", Pattern { { 960 }, {} });
    right.patterns.emplace("p-right", Pattern { { 960 }, {} });
    merged = mergeProjects(base, left, right);
    require(merged.project && merged.project->patterns.size() == 2, "Distinct added IDs merge");
    left = base; right = base;
    left.plugins.at("fx").parameters.at("gain/~") = 0.75;
    right.plugins.at("fx").parameters.at("pan") = 0.25;
    require(mergeProjects(base, left, right).project.has_value(), "Independent cached parameters merge if opaque state is unchanged");
}
void testConflictsAndIntegrity()
{
    const auto base = fixture(); auto left = base, right = base;
    left.tracks.at("a").gainDb = -3; right.tracks.at("a").gainDb = -6;
    expectConflict(mergeProjects(base, left, right), "same_property", "/tracks/a/gainDb");
    left = base; right = base;
    left.patterns.emplace("pattern", Pattern { { 960 }, {} });
    right.patterns.emplace("pattern", Pattern { { 1920 }, {} });
    expectConflict(mergeProjects(base, left, right), "concurrent_add", "/patterns/pattern");
    auto withPattern = base; withPattern.patterns.emplace("pattern", Pattern { { 960 }, {} });
    left = withPattern; right = withPattern; left.patterns.erase("pattern"); right.patterns.at("pattern").length = { 1920 };
    expectConflict(mergeProjects(withPattern, left, right), "delete_modify", "/patterns/pattern");
    left = base; right = base;
    left.tempoMap[0].bpm = 100; right.tracks.at("a").gainDb = -3;
    expectConflict(mergeProjects(base, left, right), "time_context", "/tempoMap");
    left = base; right = base;
    left.routes.at("out-a").gainDb = -3; right.routes.at("out-b").gainDb = -6;
    expectConflict(mergeProjects(base, left, right), "routing_context", "/routes");
    left = base; right = base;
    left.plugins.at("fx").stateHash = std::string(64, 'b'); right.plugins.at("fx").parameters.at("pan") = 0.25;
    expectConflict(mergeProjects(base, left, right), "opaque_plugin_state", "/plugins/fx");
    // Each side is valid, but their independent changes collide in the global ID namespace.
    left = base; right = base;
    left.patterns.emplace("collision", Pattern { { 960 }, {} });
    right.automation.emplace("collision", AutomationLane { AutomationTarget::trackGain, "a", "", {} });
    const auto invalid = mergeProjects(base, left, right);
    require(!invalid.project && !invalid.issues.empty(), "Merged model is revalidated before returning");
    require(std::any_of(invalid.issues.begin(), invalid.issues.end(), [](const auto& issue) { return issue.code == "duplicate_id"; }), "Cross-collection ID collision is diagnosed");
    right = base; right.id = "other";
    require(!mergeProjects(base, base, right).issues.empty(), "Three-way merge rejects different project identities");
}
}
int main()
{
    try {
        testDiff(); testIndependentChanges(); testConflictsAndIntegrity();
        std::cout << checks << " diff/merge checks passed\n"; return 0;
    } catch (const std::exception& e) {
        std::cerr << "Diff test failed after " << checks << " checks: " << e.what() << '\n'; return 1;
    }
}
