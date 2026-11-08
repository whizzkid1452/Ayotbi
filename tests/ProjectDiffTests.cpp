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

void addTrack(Project& project, const Id& id, TrackKind kind = TrackKind::audio)
{
    project.tracks.emplace(id, Track { id, kind });
    project.trackOrder.push_back(id);
    project.routes.emplace("out-" + id, Route { id });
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
    const auto timeAndMix = mergeProjects(base, left, right);
    require(timeAndMix.project && timeAndMix.project->tempoMap[0].bpm == 100 && timeAndMix.project->tracks.at("a").gainDb == -3, "Independent tempo and mix edits conflicted");
    left = base; right = base;
    left.routes.at("out-a").gainDb = -3; right.routes.at("out-b").gainDb = -6;
    const auto routes = mergeProjects(base, left, right);
    require(routes.project && routes.project->routes.at("out-a").gainDb == -3 && routes.project->routes.at("out-b").gainDb == -6, "Independent routing gains conflicted");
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

void testOrdering()
{
    auto base = fixture(); auto left = base, right = base;
    addTrack(left, "x"); left.trackOrder = { "x", "a", "b" };
    addTrack(right, "y");
    auto result = mergeProjects(base, left, right);
    require(result.project && result.project->trackOrder == std::vector<Id> { "x", "a", "b", "y" }, "Disjoint anchored insertions did not merge");
    require(mergeProjects(base, right, left).project == result.project, "Order merge selected a branch by direction");

    left.trackOrder = { "a", "x", "b" }; right.trackOrder = { "a", "y", "b" };
    result = mergeProjects(base, left, right);
    expectConflict(result, "order_context", "/trackOrder");
    require(result.conflicts.front().requiredOrder == std::vector<Id> { "a", "b", "x", "y" }, "Required order members wrong");
    const auto chooseSide = mergeProjects(base, left, right, { { "/trackOrder", MergeSide::left } });
    require(!chooseSide.project && chooseSide.issues.front().code == "resolution_order_members", "Side choice discarded an independent addition");
    const auto manual = mergeProjects(base, left, right, { { "/trackOrder", std::vector<Id> { "a", "y", "x", "b" } } });
    require(manual.project && manual.project->trackOrder == std::vector<Id> { "a", "y", "x", "b" } && manual.project->tracks.size() == 4, "Explicit order did not keep all tracks");
    require(!mergeProjects(base, left, right, { { "/trackOrder", std::vector<Id> { "a", "x", "x", "b" } } }).project, "Duplicate manual order accepted");

    addTrack(base, "c"); left = base; right = base;
    left.trackOrder = { "b", "a", "c" }; right.trackOrder = { "a", "c", "b" }; right.tracks.at("c").gainDb = -7;
    expectConflict(mergeProjects(base, left, right), "order_context", "/trackOrder");
    result = mergeProjects(base, left, right, { { "/trackOrder", MergeSide::left } });
    require(result.project && result.project->trackOrder == left.trackOrder && result.project->tracks.at("c").gainDb == -7, "Order selection discarded independent mix edit");

    left = base; right = base;
    left.plugins.emplace("fx-l", Plugin { PluginFormat::vst3, "left-effect" }); left.tracks.at("a").pluginChain = { "fx-l", "fx" };
    right.plugins.emplace("fx-r", Plugin { PluginFormat::vst3, "right-effect" }); right.tracks.at("a").pluginChain = { "fx", "fx-r" };
    result = mergeProjects(base, left, right);
    require(result.project && result.project->tracks.at("a").pluginChain == std::vector<Id> { "fx-l", "fx", "fx-r" }, "Independent chain insertions lost signal order");
    right.tracks.at("a").pluginChain = { "fx-r", "fx" };
    expectConflict(mergeProjects(base, left, right), "order_context", "/tracks/a/pluginChain");
}

void testTimeAndSources()
{
    auto base = fixture();
    base.tempoMap.push_back({ "tempo-late", { 1920 }, 120 });
    base.patterns.emplace("pattern", Pattern { { 960 }, { { "note", { { 0 }, { 120 }, 60, 80 } } } });
    auto left = base, right = base;
    left.tempoMap.front().bpm = 100;
    right.tempoMap.back().bpm = 130;
    auto result = mergeProjects(base, left, right);
    require(result.project && result.project->tempoMap.front().bpm == 100 && result.project->tempoMap.back().bpm == 130, "Independent tempo point IDs did not merge");
    right.tempoMap.front().bpm = 115;
    expectConflict(mergeProjects(base, left, right), "same_property", "/tempoMap/tempo-initial/bpm");

    right = base;
    right.patterns.at("pattern").notes.at("note").position = { 240 }; right.tracks.at("b").pan = 0.5;
    result = mergeProjects(base, left, right);
    expectConflict(result, "time_context", "/tempoMap");
    require(result.conflicts.front().related.size() == 1 && result.conflicts.front().related.front().path == "/patterns", "Timeline dependency not bound to tempo decision");
    result = mergeProjects(base, left, right, { { "/tempoMap", MergeSide::right } });
    require(result.project && result.project->tempoMap == base.tempoMap && result.project->patterns == right.patterns
        && result.project->tracks.at("b").pan == 0.5, "Time choice did not keep selected context and independent edit");
    left = base; right = base;
    left.tempoMap.insert(left.tempoMap.begin() + 1, { "left-point", { 960 }, 108 });
    right.tempoMap.insert(right.tempoMap.begin() + 1, { "right-point", { 960 }, 110 });
    result = mergeProjects(base, left, right);
    expectConflict(result, "integrity", "");
    require(result.issues.front().code == "invalid_time_order", "Coincident tempo points were not rejected");

    left = base; right = base;
    left.patterns.at("pattern").notes.erase("note"); right.patterns.at("pattern").notes.at("note").velocity = 99;
    expectConflict(mergeProjects(base, left, right), "delete_modify", "/patterns/pattern/notes/note");
    result = mergeProjects(base, left, right, { { "/patterns/pattern/notes/note", MergeSide::right } });
    require(result.project && result.project->patterns.at("pattern").notes.at("note").velocity == 99, "Selected note edit was not preserved");

    const std::string first(64, 'a'), second(64, 'b');
    base.assets.emplace(first, AudioAsset { 48000, 1, { 1000 } });
    base.assets.emplace(second, AudioAsset { 48000, 1, { 1000 } });
    base.audioClips.emplace("clip", AudioClip { "a", first, {}, {}, { 1000 } });
    left = base; right = base;
    left.audioClips.at("clip").assetHash = second; right.audioClips.at("clip").sourceLength = { 500 };
    expectConflict(mergeProjects(base, left, right), "audio_source_context", "/audioClips/clip");
    right = base; right.audioClips.at("clip").gainDb = -6;
    result = mergeProjects(base, left, right);
    require(result.project && result.project->audioClips.at("clip").assetHash == second && result.project->audioClips.at("clip").gainDb == -6, "Source replacement lost independent clip gain");
}

void testDependencyResolution()
{
    auto base = fixture(); auto left = base, right = base;
    left.plugins.at("fx").stateHash = std::string(64, 'c'); right.plugins.at("fx").bypassed = true;
    auto result = mergeProjects(base, left, right);
    require(result.project && result.project->plugins.at("fx").bypassed && result.project->plugins.at("fx").stateHash == left.plugins.at("fx").stateHash, "Opaque state and host bypass are independent");

    base.automation.emplace("lane", AutomationLane { AutomationTarget::trackGain, "a", "", { { "point", { { 0 }, -6 } } } });
    left = base; right = base;
    left.automation.at("lane").targetId = "b"; right.automation.at("lane").points.at("point").value = -12;
    expectConflict(mergeProjects(base, left, right), "automation_target", "/automation/lane");

    base.tracks.at("b").kind = TrackKind::bus;
    left = base; right = base;
    left.routes.at("out-a").destinationTrackId = "b"; right.routes.at("out-b").gainDb = -9;
    expectConflict(mergeProjects(base, left, right), "routing_context", "/routes");

    base.tracks.at("a").kind = TrackKind::bus;
    addTrack(base, "c", TrackKind::bus); addTrack(base, "d", TrackKind::bus);
    base.routes.at("out-b").destinationTrackId = "c"; base.routes.at("out-d").destinationTrackId = "a";
    left = base; right = base;
    left.routes.at("out-a").destinationTrackId = "b"; right.routes.at("out-c").destinationTrackId = "d";
    result = mergeProjects(base, left, right);
    expectConflict(result, "integrity", "");
    require(std::any_of(result.issues.begin(), result.issues.end(), [](const auto& issue) { return issue.code == "routing_cycle"; }), "Combined routing cycle not diagnosed");
    const auto choose = mergeProjects(base, left, right, { { "", MergeSide::right } });
    require(choose.project == right && choose.conflicts.empty() && choose.issues.empty(), "Explicit integrity alternative failed validation");

    left = base; right = base;
    left.tracks.at("a").gainDb = -3; right.tracks.at("a").gainDb = -6;
    const auto duplicate = mergeProjects(base, left, right, { { "/tracks/a/gainDb", MergeSide::left }, { "/tracks/a/gainDb", MergeSide::right } });
    require(!duplicate.project && duplicate.issues.front().code == "duplicate_resolution", "Duplicate choices silently selected a side");
    const auto unknown = mergeProjects(base, left, right, { { "/routes", MergeSide::left } });
    require(!unknown.project && unknown.issues.back().code == "resolution_not_found", "Unknown choice silently ignored");
}
}
int main()
{
    try {
        testDiff(); testIndependentChanges(); testConflictsAndIntegrity();
        testOrdering(); testTimeAndSources(); testDependencyResolution();
        std::cout << checks << " diff/merge checks passed\n"; return 0;
    } catch (const std::exception& e) {
        std::cerr << "Diff test failed after " << checks << " checks: " << e.what() << '\n'; return 1;
    }
}
