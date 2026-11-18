#include "project/LatencyPlan.h"
#include "project/Editor.h"
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace ayotbi::project;
namespace {
int checks = 0;
void require(bool valid, const char* message) { ++checks; if (!valid) throw std::runtime_error(message); }
Project fixture()
{
    Project project; project.id = "song";
    for (const auto* id : { "a", "b", "bus", "fx" }) {
        Track track; track.name = id; if (std::string(id) == "bus" || std::string(id) == "fx") track.kind = TrackKind::bus;
        const auto plugin = std::string(id) + "-plugin"; track.pluginChain = { plugin };
        project.plugins.emplace(plugin, Plugin { PluginFormat::vst3, "test" }); project.tracks.emplace(id, track); project.trackOrder.push_back(id);
        Route route; route.sourceTrackId = id; if (std::string(id) == "a") route.destinationTrackId = "bus";
        project.routes.emplace(std::string(id) + "-out", route);
    }
    project.routes.emplace("a-send", Route { "a", "fx", RouteKind::send, -6, false });
    project.routes.emplace("b-send", Route { "b", "bus", RouteKind::send, -12, true }); return project;
}
LatencyPlan plan(const Project& project, const PluginLatencySamples& plugins)
{
    auto result = planLatency(project, plugins); require(std::holds_alternative<LatencyPlan>(result), "Valid latency plan rejected"); return std::get<LatencyPlan>(std::move(result));
}
void run()
{
    const auto project = fixture(); const PluginLatencySamples reports { { "a-plugin", 100 }, { "b-plugin", 600 }, { "bus-plugin", 200 }, { "fx-plugin", 400 } };
    const auto result = plan(project, reports);
    require(result.masterSamples == 800 && result.tracks.at("a").accumulatedSamples == 100 && result.tracks.at("bus").processingSamples == 200 && result.tracks.at("bus").accumulatedSamples == 800, "Nested bus critical path differs");
    require(result.routeCompensationSamples.at("a-out") == 500 && result.routeCompensationSamples.at("b-send") == 0
        && result.routeCompensationSamples.at("b-out") == 200 && result.routeCompensationSamples.at("fx-out") == 300, "Parallel route alignment differs");
    auto keyed = project;
    keyed.schemaVersion = sidechainProjectSchema;
    keyed.tracks.at("a").pluginChain.push_back("keyed");
    keyed.plugins.emplace("keyed", Plugin { PluginFormat::vst3, "test" }).first->second.sidechainSource = "b";
    auto keyedReports = reports;
    keyedReports.emplace("keyed", 50);
    const auto keyedPlan = plan(keyed, keyedReports);
    require(keyedPlan.tracks.at("a").processingSamples == 150 && keyedPlan.tracks.at("a").accumulatedSamples == 650
        && keyedPlan.masterSamples == 1050 && keyedPlan.routeCompensationSamples.at("b-send") == 50,
        "Key latency was not aligned at its plugin slot");
    keyed.tracks.at("b").enabled = false;
    require(plan(keyed, keyedReports).tracks.at("a").accumulatedSamples == 150, "Disabled sidechain delayed its target");

    auto bypassed = project; bypassed.plugins.at("a-plugin").bypassed = true; bypassed.plugins.at("bus-plugin").bypassed = true;
    require(plan(bypassed, reports).masterSamples == result.masterSamples, "Bypass changed retained-latency policy");
    auto bad = reports; bad.erase("a-plugin"); require(std::holds_alternative<ValidationIssues>(planLatency(project, bad)), "Missing plugin report accepted");
    bad = reports; bad.at("a-plugin") = -1; require(std::holds_alternative<ValidationIssues>(planLatency(project, bad)), "Negative plugin latency accepted");
    bad = reports; bad.at("b-plugin") = std::numeric_limits<int>::max();
    const auto overflow = std::get<ValidationIssues>(planLatency(project, bad)); require(overflow.front().code == "latency_overflow", "Path latency overflow not rejected");
    auto chain = project; chain.tracks.at("a").pluginChain.push_back("extra"); chain.plugins.emplace("extra", Plugin { PluginFormat::vst3, "test" });
    bad = reports; bad.emplace("extra", std::numeric_limits<int>::max()); require(std::holds_alternative<ValidationIssues>(planLatency(chain, bad)), "Track latency overflow accepted");
    const auto originalJson = std::get<std::string>(writeProjectJson(project)); require(originalJson.find("bypassed") == std::string::npos, "Default bypass changed legacy canonical JSON");
    require(std::get<Project>(readProjectJson(originalJson)) == project, "Legacy project without bypass failed to read");
    auto encoded = std::get<std::string>(writeProjectJson(bypassed)); require(encoded.find("\"bypassed\": true") != std::string::npos && std::get<Project>(readProjectJson(encoded)) == bypassed, "Bypass did not round trip");
    auto malformed = encoded; const auto field = malformed.find("\"bypassed\": true"); malformed.replace(field, std::string("\"bypassed\": true").size(), "\"bypassed\": \"true\"");
    require(std::holds_alternative<ValidationIssues>(readProjectJson(malformed)), "Non-boolean bypass accepted");
    malformed = encoded; malformed.replace(field, std::string("\"bypassed\"").size(), "\"unknown\""); require(std::holds_alternative<ValidationIssues>(readProjectJson(malformed)), "Unknown plugin field accepted");
    Editor editor(project, "generation"); auto plugin = project.plugins.at("a-plugin"); plugin.bypassed = true;
    require(editor.execute({ "bypass", "generation", 0, Apply { { Put<Plugin> { "a-plugin", plugin, PutMode::replace } } } }).accepted, "Bypass command rejected");
    require(editor.snapshot().project->plugins.at("a-plugin").parameters == project.plugins.at("a-plugin").parameters && editor.snapshot().project->plugins.at("a-plugin").stateHash == project.plugins.at("a-plugin").stateHash, "Bypass changed plugin content");
    require(editor.execute({ "undo", "generation", 1, Undo {} }).accepted && *editor.snapshot().project == project, "Bypass Undo differs");
    Project deep; deep.id = "deep";
    for (int index = 0; index < 1000; ++index) {
        const auto id = "bus-" + std::to_string(index); Track track; track.name = id; track.kind = TrackKind::bus;
        deep.tracks.emplace(id, track); deep.trackOrder.push_back(id); Route route; route.sourceTrackId = id;
        if (index < 999) route.destinationTrackId = "bus-" + std::to_string(index + 1); deep.routes.emplace("out-" + std::to_string(index), route);
    }
    require(plan(deep, {}).tracks.size() == 1000, "Deep acyclic latency graph failed");
}
}
int main()
{
    try { run(); std::cout << checks << " latency/bypass checks passed\n"; return 0; }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
