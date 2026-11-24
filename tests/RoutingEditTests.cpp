#include "project/RoutingEdit.h"
#include "project/MissingPlugins.h"
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace ayotbi::project;
namespace {
int checks = 0;
void require(bool condition, const char* message) { ++checks; if (!condition) throw std::runtime_error(message); }
Project fixture()
{
    Project project; project.id = "song";
    for (const auto* id : { "a", "b", "bus", "fx" }) {
        Track track; track.name = id; if (std::string(id) == "bus" || std::string(id) == "fx") track.kind = TrackKind::bus;
        project.tracks.emplace(id, track); project.trackOrder.push_back(id); project.routes.emplace(std::string(id) + "-out", Route { id });
    }
    project.routes.at("a-out").destinationTrackId = "bus";
    project.routes.emplace("a-fx", Route { "a", "fx", RouteKind::send, -6, true });
    project.routes.emplace("b-fx", Route { "b", "fx", RouteKind::send, -3, false });
    require(validateProject(project).empty(), "Routing fixture invalid"); return project;
}
Apply plan(const Project& project, RoutingEdit edit)
{
    auto result = planRoutingEdit(project, edit); require(std::holds_alternative<Apply>(result), "Valid route plan rejected"); return std::get<Apply>(std::move(result));
}
void reject(const Project& project, RoutingEdit edit, const char* code = nullptr)
{
    const auto result = planRoutingEdit(project, edit); const auto* errors = std::get_if<ValidationIssues>(&result);
    require(errors && !errors->empty(), "Invalid routing edit accepted"); if (code) require(errors->front().code == code, "Unexpected routing error");
}
void missingPluginSignals()
{
    auto project = fixture();
    project.schemaVersion = sidechainProjectSchema;
    Track independent;
    independent.name = "Keys";
    project.tracks.emplace("keys", independent);
    project.trackOrder.push_back("keys");
    project.routes.emplace("keys-out", Route { "keys" });
    Plugin effect;
    effect.identifier = "VST3:Maker:Effect:41";
    project.plugins.emplace("missing", effect);
    project.tracks.at("a").pluginChain = { "missing" };
    Plugin compressor;
    compressor.identifier = "VST3:Maker:Compressor:42";
    compressor.sidechainSource = "a";
    project.plugins.emplace("detector", compressor);
    project.tracks.at("b").pluginChain = { "detector" };
    require(validateProject(project).empty(), "Missing-plugin fixture is invalid");

    const auto original = project;
    const auto report = missingPluginImpact(project, { "missing" });
    require(project == original && report.ownerByInstance.at("missing") == "a", "Inspection must preserve the complete model");
    for (const auto* track : { "a", "b", "bus", "fx" })
        require(report.signalsByTrack.at(track).contains("missing"), "Missing device did not propagate to a signal consumer");
    require(!report.signalsByTrack.contains("keys") && report.masterSignal.contains("missing"), "Independent track was marked or master omitted");

    auto changed = project;
    changed.tracks.at("keys").gainDb = -6.0;
    require(preservesMissingPlugins(project, changed, { "missing" }), "Independent gain is locked by an unrelated plugin");
    changed.plugins.at("detector").sidechainSource.reset();
    require(!preservesMissingPlugins(project, changed, { "missing" }), "Detector wiring from a missing instance was lost");
    changed = project;
    changed.routes.at("a-out").destinationTrackId.reset();
    require(!preservesMissingPlugins(project, changed, { "missing" }), "Missing device output was rewired");
    require(missingRenderInputs(project, { "missing" }, "keys").empty()
        && missingRenderInputs(project, { "missing" }, "b").contains("missing"), "Stem eligibility ignored sidechain or independent signal");
    require(missingMixingStemInputs(project, { "missing" }, "keys").empty()
        && missingMixingStemInputs(project, { "missing" }, "bus").contains("missing"),
        "Mixing handoff checked the wrong signal tap for a missing plugin");
    const auto local = availablePluginPlayback(project, { "missing" });
    require(validateProject(local).empty() && !local.tracks.at("a").enabled && local.tracks.at("keys").enabled
        && local.plugins.contains("detector") && !local.plugins.contains("missing")
        && project == original, "Local playback graph changed the authoritative song");

    project.tracks.at("a").muted = true;
    const auto muted = missingPluginImpact(project, { "missing" });
    require(muted.signalsByTrack.contains("b") && muted.signalsByTrack.contains("fx")
        && !muted.signalsByTrack.contains("bus"), "Muted detector key followed its regular audio output");
    project.plugins.at("detector").bypassed = true;
    require(missingPluginImpact(project, { "missing" }).masterSignal.empty(), "Bypassed detector introduced a dependency");
    project.plugins.at("missing").bypassed = true;
    const auto bypassed = missingPluginImpact(project, { "missing" });
    require(bypassed.ownerByInstance.contains("missing") && bypassed.signalsByTrack.empty(), "Bypass lost instance ownership or affected audible paths");

    auto multiOut = fixture();
    multiOut.schemaVersion = instrumentOutputProjectSchema;
    multiOut.tracks.at("a").kind = TrackKind::midi;
    multiOut.plugins = { { "kit", effect }, { "insert", effect } };
    multiOut.tracks.at("a").pluginChain = { "kit", "insert" };
    multiOut.routes.erase("a-fx");
    multiOut.routes.emplace("aux", Route { "a", "fx", RouteKind::instrumentOutput, 0, false, InstrumentOutput { "kit", 1 } });
    require(validateProject(multiOut).empty(), "Multi-output fixture invalid");
    const auto ports = missingPluginImpact(multiOut, { "kit", "insert" });
    require(ports.signalsByTrack.at("fx") == std::set<Id> { "kit" }
        && ports.signalsByTrack.at("bus") == std::set<Id> { "kit", "insert" }, "Post-instrument insert leaked into auxiliary output");

}

void run()
{
    const auto original = fixture(); Editor editor(original, "generation"); int requests = 0;
    auto execute = [&](EditAction action) { const auto result = editor.execute({ "r-" + std::to_string(++requests), "generation", editor.snapshot().revision, std::move(action) }); require(result.accepted, "Routing transaction failed"); };
    auto undo = [&] { execute(Undo {}); require(*editor.snapshot().project == original, "Routing Undo lost identity or content"); };
    execute(plan(original, CreateBus { "new-bus", "new-out", "Reverb" }));
    require(editor.snapshot().project->tracks.at("new-bus").kind == TrackKind::bus && editor.snapshot().project->routes.at("new-out").sourceTrackId == "new-bus", "Bus and output not created together");
    const auto created = editor.snapshot().project; undo(); execute(Redo {}); require(*editor.snapshot().project == *created, "Bus Redo changed IDs"); undo();
    execute(plan(original, SetRoute { "a-out", { "a", "fx", RouteKind::output, -9, false } }));
    require(editor.snapshot().project->routes.at("a-out").gainDb == -9 && editor.snapshot().project->routes.at("a-out").destinationTrackId == "fx", "Output edit lost value"); undo();
    execute(plan(original, SetRoute { "new-send", { "bus", {}, RouteKind::send, -60, true }, PutMode::create }));
    require(editor.snapshot().project->routes.at("new-send").preFader, "Master pre-fader send not created"); undo();
    execute(plan(original, RemoveSend { "a-fx" })); require(!editor.snapshot().project->routes.contains("a-fx"), "Send deletion failed"); undo();
    execute(plan(original, RemoveTrack { "bus" }));
    require(!editor.snapshot().project->tracks.contains("bus") && !editor.snapshot().project->routes.contains("bus-out")
        && !editor.snapshot().project->routes.at("a-out").destinationTrackId && editor.snapshot().project->routes.contains("a-fx"), "Bus deletion failed to preserve other paths/reroute output"); undo();
    reject(original, SetRoute { "bus-out", { "bus", "bus" } }, "routing_cycle");
    auto cycle = original; cycle.routes.at("fx-out").destinationTrackId = "bus";
    reject(cycle, SetRoute { "bus-out", { "bus", "fx" } }, "routing_cycle");
    reject(original, SetRoute { "self", { "fx", "fx", RouteKind::send }, PutMode::create }, "routing_cycle");
    reject(original, SetRoute { "wrong", { "a", "b", RouteKind::send }, PutMode::create }, "invalid_route_target");
    reject(original, SetRoute { "a-out", { "b" } }, "route_identity"); reject(original, SetRoute { "a-out", { "a", {}, RouteKind::send } }, "route_identity");
    reject(original, SetRoute { "a-out", { "a" }, PutMode::create }, "route_identity");
    reject(original, RemoveSend { "a-out" }, "missing_send"); reject(original, RemoveTrack { "absent" }, "missing_track");
    reject(original, CreateBus { "a", "fresh", "Bus" }, "duplicate_id"); reject(original, CreateBus { "new", "fresh", "" }, "missing_name");
    reject(original, CreateBus { "tempo-initial", "fresh", "Bus" });
    for (double gain : { -60.01, 6.01, std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN() })
        reject(original, SetRoute { "a-out", { "a", {}, RouteKind::output, gain } }, "route_gain_range");
    auto all = routingAudibility(original); require(all.tracks.size() == 4 && all.routes.size() == 6, "No-solo routing cut a path");
    auto solo = original; solo.tracks.at("bus").solo = true; auto audible = routingAudibility(solo);
    require(audible.tracks == std::set<Id> { "a", "bus" } && audible.routes == std::set<Id> { "a-out", "bus-out" }, "Solo bus leaked a feeder's other send");
    solo = original; solo.tracks.at("a").solo = true; audible = routingAudibility(solo);
    require(audible.tracks == std::set<Id> { "a", "bus", "fx" } && audible.routes == std::set<Id> { "a-out", "a-fx", "bus-out", "fx-out" }, "Solo source included unrelated bus feeder");
    solo = original; solo.tracks.at("bus").muted = true; audible = routingAudibility(solo);
    require(audible.routes.contains("a-fx") && audible.routes.contains("a-out") && !audible.routes.contains("bus-out"), "Bus mute incorrectly cut source's other destination");
    solo.tracks.at("a").muted = true; audible = routingAudibility(solo); require(!audible.routes.contains("a-out") && !audible.routes.contains("a-fx"), "Track mute left pre-fader send audible");

    auto disabledSolo = original.tracks.at("a");
    disabledSolo.enabled = false;
    disabledSolo.solo = true;
    execute(Apply { { Put<Track> { "a", disabledSolo, PutMode::replace } } });
    audible = routingAudibility(*editor.snapshot().project);
    require(!audible.routes.contains("a-out") && !audible.routes.contains("a-fx") && audible.routes.contains("b-out"),
        "Disabled solo track left sends audible or silenced other tracks");
    undo();

    auto owned = original; const std::string hash(64, 'a'); owned.assets.emplace(hash, AudioAsset { 48000, 2, { 100 } });
    owned.audioClips.emplace("clip", AudioClip { "a", hash, {}, {}, { 100 } });
    owned.tracks.at("a").pluginChain = { "plugin" }; owned.plugins.emplace("plugin", Plugin { PluginFormat::vst3, "gain", {}, { { "gain", 0.5 } } });
    owned.automation.emplace("gain-auto", AutomationLane { AutomationTarget::trackGain, "a", {}, { { "point", { {}, -3 } } } });
    owned.automation.emplace("plugin-auto", AutomationLane { AutomationTarget::pluginParameter, "plugin", "gain", {} });
    require(validateProject(owned).empty(), "Owned fixture invalid"); Editor deletion(owned, "delete-generation");
    auto removed = deletion.execute({ "delete", "delete-generation", 0, plan(owned, RemoveTrack { "a" }) }); require(removed.accepted, "Owned track deletion failed");
    const auto after = deletion.snapshot().project; require(after->audioClips.empty() && after->plugins.empty() && after->automation.empty() && after->assets == owned.assets && after->routes.size() == 4, "Track deletion left dangling objects or removed content");
    require(deletion.execute({ "undo", "delete-generation", 1, Undo {} }).accepted && *deletion.snapshot().project == owned, "Delete Undo lost owned data");
    require(deletion.referencedContent().contains(hash), "Deletion history lost protected content");
    auto midi = original; midi.tracks.at("a").kind = TrackKind::midi; midi.patterns.emplace("shared", Pattern { { 960 }, {} });
    midi.midiClips.emplace("notes-a", MidiClip { "a", "shared", {}, {}, { 960 } }); midi.tracks.at("b").kind = TrackKind::midi;
    midi.midiClips.emplace("notes-b", MidiClip { "b", "shared", {}, {}, { 960 } }); Editor midiEditor(midi, "midi-generation");
    require(midiEditor.execute({ "delete", "midi-generation", 0, plan(midi, RemoveTrack { "a" }) }).accepted, "MIDI deletion failed");
    require(midiEditor.snapshot().project->patterns == midi.patterns && midiEditor.snapshot().project->midiClips.contains("notes-b"), "Track deletion removed shared pattern");
}
}
int main()
{
    try { missingPluginSignals(); run(); std::cout << checks << " routing edit checks passed\n"; return 0; }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
