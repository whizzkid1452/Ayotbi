#include "project/Editor.h"
#include "project/PluginChainEdit.h"

#include <algorithm>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace ayotbi::project;
namespace {
int checks = 0;
void require(bool condition, const char* message)
{
    ++checks;
    if (!condition) throw std::runtime_error(message);
}
Project emptyProject()
{
    Project p; p.id = "song"; p.name = "곡"; return p;
}
EditRequest request(std::string id, Revision revision, EditAction action)
{
    return { std::move(id), "activation-a", revision, std::move(action), 1 };
}
void expectError(const EditResult& result, const std::string& code)
{
    require(!result.accepted, "Invalid request must fail");
    require(std::any_of(result.errors.begin(), result.errors.end(), [&](const auto& e) { return e.code == code; }), "Expected error code");
}
Apply createTrack()
{
    return { { Put<Track> { "audio", Track { "보컬" } }, SetTrackOrder { { "audio" } },
               Put<Route> { "output", Route { "audio" } } } };
}
void testPresetUndoState()
{
    auto source = emptyProject();
    source.trackOrder = { "audio" };
    Track track { "Preset track" };
    track.pluginChain = { "native" };
    source.tracks.emplace("audio", std::move(track));
    source.routes.emplace("output", Route { "audio" });
    Plugin preset;
    preset.identifier = "VST3:hosted";
    preset.stateHash = std::string(64, 'a');
    preset.parameters.emplace("gain", 0.5);
    source.plugins.emplace("native", preset);

    auto live = preset;
    live.stateHash = std::string(64, 'b');
    const Apply replace { { Put<Plugin> { "native", preset, PutMode::replace } },
        { Put<Plugin> { "native", live, PutMode::replace } } };
    Editor editor(source, "activation-a");
    const auto operation = request("preset", 0, replace);
    const auto rejected = editor.execute(request("preset-failed", 0, replace), [](const ProjectSnapshot&) {
        return ValidationIssues { { "engine", "refused", "could not load" } };
    });
    expectError(rejected, "refused");
    require(*editor.snapshot().project == source && !editor.canUndo(), "Rejected preset modified history");

    const auto result = editor.execute(operation);
    require(result.accepted && result.revision == 1 && result.changedPaths == std::vector<std::string> { "plugins/native" },
        "An opaque live change must be replaced even when the preset matches the stored document");
    require(editor.execute(operation) == result, "Repeating a preset request applied it twice");
    auto altered = replace;
    altered.pluginUndoStates.front().value.stateHash = std::string(64, 'c');
    expectError(editor.execute(request("preset", 0, altered)), "request_id_conflict");
    require(editor.execute(request("undo-preset", 1, Undo {})).accepted && editor.snapshot().project->plugins.at("native") == live
        && !editor.canUndo(), "One Undo did not restore the selected plugin's opaque live state");
    require(editor.execute(request("redo-preset", 2, Redo {})).accepted && *editor.snapshot().project == source,
        "Redo could not restore the replacement");
}

void testPluginChainEdit()
{
    auto source = emptyProject();
    source.trackOrder = { "audio" };
    Track track { "보컬" };
    track.pluginChain = { "compressor", "delay" };
    source.tracks.emplace("audio", track);
    source.routes.emplace("output", Route { "audio" });

    Plugin compressor;
    compressor.identifier = "VST3:compressor";
    compressor.parameters.emplace("threshold", 0.5);
    Plugin delay;
    delay.identifier = "VST3:delay";
    source.plugins.emplace("compressor", compressor);
    source.plugins.emplace("delay", delay);
    source.automation.emplace("threshold-curve", AutomationLane {
        AutomationTarget::pluginParameter, "compressor", "threshold", { { "point", AutomationPoint { { 0 }, 0.4 } } } });
    source.automation.emplace("volume-curve", AutomationLane { AutomationTarget::trackGain, "audio" });

    Editor editor(source, "activation-a");
    const auto submit = [&](const Id& requestId, const Id& plugin, const PluginChainEdit& operation) {
        const auto current = editor.snapshot();
        auto planned = planPluginChainEdit(*current.project, "audio", plugin, operation);
        require(std::holds_alternative<Apply>(planned), "Plugin chain edit should plan");
        require(editor.execute(request(requestId, current.revision, std::get<Apply>(std::move(planned)))).accepted,
            "Plugin chain edit should commit atomically");
    };
    const auto rejected = planPluginChainEdit(source, "audio", "compressor", MovePluginInChain { PluginChainDirection::earlier });
    require(std::holds_alternative<ValidationIssues>(rejected), "An out-of-range move should fail");
    submit("move-effect", "delay", MovePluginInChain { PluginChainDirection::earlier });
    const auto moved = editor.snapshot();
    require(moved.project->tracks.at("audio").pluginChain == std::vector<Id> { "delay", "compressor" }
        && moved.project->automation == source.automation, "Moving a plug-in changed its automation");

    Plugin reverb;
    reverb.identifier = "VST3:reverb";
    submit("replace-effect", "compressor", ReplacePluginInChain { "reverb", reverb });
    const auto replaced = editor.snapshot();
    require(replaced.project->tracks.at("audio").pluginChain == std::vector<Id> { "delay", "reverb" }
        && !replaced.project->plugins.contains("compressor") && replaced.project->plugins.at("reverb") == reverb,
        "Replacement did not preserve the selected chain slot");
    require(!replaced.project->automation.contains("threshold-curve") && replaced.project->automation.contains("volume-curve"),
        "Replacement must remove only automation of the retired plug-in");
    require(editor.execute(request("undo-replace", replaced.revision, Undo {})).accepted
        && *editor.snapshot().project == *moved.project, "One Undo should restore replaced plug-in and its automation");

    submit("remove-effect", "compressor", RemovePluginFromChain {});
    const auto removed = editor.snapshot();
    require(removed.project->tracks.at("audio").pluginChain == std::vector<Id> { "delay" }
        && !removed.project->plugins.contains("compressor") && !removed.project->automation.contains("threshold-curve"),
        "Removal left stale references");
    require(editor.execute(request("undo-remove", removed.revision, Undo {})).accepted
        && *editor.snapshot().project == *moved.project, "One Undo should restore removed plug-in and its automation");
}

void testAtomicHistory()
{
    Editor editor(emptyProject(), "activation-a");
    const auto original = editor.snapshot();
    const auto create = request("create", 0, createTrack());
    const auto created = editor.execute(create);
    require(created.accepted && created.revision == 1, "Atomic track and route creation succeeds");
    require(created.changedPaths == std::vector<std::string> { "routes/output", "trackOrder", "tracks/audio" }, "Changed paths are deterministic");
    require(original.project->tracks.empty(), "Prior snapshot is immutable");
    require(editor.canUndo() && !editor.canRedo(), "Creation adds one undo step");
    require(editor.execute(create) == created, "Retry preserves the exact result");
    require(editor.snapshot().revision == 1, "Retry does not change revision");

    const auto beforeFailure = editor.snapshot();
    auto partial = request("partial", 1, Apply { { SetSettings { "changed" }, Erase<Track> { "missing" } } });
    const auto failed = editor.execute(partial);
    expectError(failed, "missing_object");
    require(failed.errors.front().path == "commands/1/missing", "Command errors identify their index");
    require(editor.snapshot().project == beforeFailure.project && editor.snapshot().revision == 1, "Mid-transaction failure leaves state unchanged");
    const auto dangling = editor.execute(request("dangling", 1, Apply { { Erase<Track> { "audio" } } }));
    expectError(dangling, "missing_track");
    require(editor.snapshot().project == beforeFailure.project, "Final integrity failure rolls back every command");

    auto changedTrack = editor.snapshot().project->tracks.at("audio"); changedTrack.gainDb = -3.0;
    const auto changed = editor.execute(request("gain", 1, Apply { { Put<Track> { "audio", changedTrack, PutMode::replace } } }));
    require(changed.accepted && changed.revision == 2, "Track replacement increments revision");
    require(editor.execute(partial) == failed, "Failed retry preserves its original revision and errors");
    require(editor.execute(create) == created, "Old successful request replays after other edits");
    auto conflicting = create; std::get<Apply>(conflicting.action).commands.clear();
    expectError(editor.execute(conflicting), "request_id_conflict");
    expectError(editor.execute(request("stale", 1, Undo {})), "stale_revision");
    auto undo = request("undo", 2, Undo {});
    const auto undone = editor.execute(undo);
    require(undone.accepted && undone.revision == 3, "Undo increments revision rather than rolling it back");
    require(editor.snapshot().project->tracks.at("audio").gainDb == 0.0, "Undo restores exact previous state");
    require(editor.execute(undo) == undone && editor.snapshot().revision == 3, "Retried undo runs once");
    require(editor.canRedo(), "Undo exposes redo");
    const auto noop = editor.execute(request("noop", 3, Apply {}));
    require(noop.accepted && noop.revision == 3 && noop.changedPaths.empty(), "No-op preserves revision");
    require(editor.canRedo(), "No-op preserves redo");
    const auto redone = editor.execute(request("redo", 3, Redo {}));
    require(redone.accepted && redone.revision == 4 && *editor.snapshot().project != *beforeFailure.project, "Redo restores edited state");
    require(editor.snapshot().project->tracks.at("audio").gainDb == -3.0, "Redo restores gain");
    require(editor.execute(request("undo-again", 4, Undo {})).accepted, "Second undo succeeds");
    require(editor.execute(request("branch", 5, Apply { { SetSettings { "별도 편집" } } })).accepted, "Edit after undo succeeds");
    require(!editor.canRedo(), "Edit after undo discards redo");
    expectError(editor.execute(request("empty-redo", 6, Redo {})), "nothing_to_redo");
    require(editor.execute(request("undo-branch", 6, Undo {})).accepted, "Undo branch edit");
    require(editor.execute(request("undo-create", 7, Undo {})).accepted, "Whole creation undo");
    require(*editor.snapshot().project == *original.project, "Undo creation removes track, order and route together");
    expectError(editor.execute(request("empty-undo", 8, Undo {})), "nothing_to_undo");
}

void testAllObjectCommandsAndPins()
{
    Editor editor(emptyProject(), "activation-a");
    const auto hash = std::string(64, 'a');
    const auto stateHash = std::string(64, 'b');
    Apply all { {
        Put<Track> { "audio", Track { "Audio", TrackKind::audio, 0, 0, false, false, { "fx" } } },
        Put<Track> { "midi", Track { "MIDI", TrackKind::midi } },
        SetTrackOrder { { "audio", "midi" } },
        Put<Route> { "out-a", Route { "audio" } }, Put<Route> { "out-m", Route { "midi" } },
        Put<AudioAsset> { hash, AudioAsset { 48000, 2, { 96000 } } },
        Put<AudioClip> { "clip", AudioClip { "audio", hash, { 0 }, { 0 }, { 48000 } } },
        Put<Pattern> { "pattern", Pattern { { 960 }, { { "note", Note { { 0 }, { 240 } } } } } },
        Put<MidiClip> { "midi-clip", MidiClip { "midi", "pattern", { 0 }, { 0 }, { 960 } } },
        Put<Plugin> { "fx", Plugin { PluginFormat::vst3, "test.fx", stateHash, { { "gain", 0.5 } } } },
        Put<AutomationLane> { "lane", AutomationLane { AutomationTarget::pluginParameter, "fx", "gain", { { "point", { { 0 }, 0.5 } } } } },
        SetTimeMap { { { "tempo-new", { 0 }, 140 } }, { { "meter-new", { 0 }, 3, 4 } } }
    } };
    require(editor.execute(request("all", 0, all)).accepted, "All entity types and time maps are editable");
    const auto full = editor.snapshot();
    require(editor.referencedContent() == std::set<std::string> { hash, stateHash }, "Assets and plugin states are pinned");
    Apply remove { { Erase<Track> { "audio" }, Erase<Track> { "midi" }, SetTrackOrder {},
        Erase<Route> { "out-a" }, Erase<Route> { "out-m" }, Erase<AudioAsset> { hash }, Erase<AudioClip> { "clip" },
        Erase<Pattern> { "pattern" }, Erase<MidiClip> { "midi-clip" }, Erase<Plugin> { "fx" }, Erase<AutomationLane> { "lane" } } };
    require(editor.execute(request("remove", 1, remove)).accepted, "Explicit related removals are one valid transaction");
    require(editor.snapshot().project->tracks.empty(), "Removal applied");
    require(editor.referencedContent() == std::set<std::string> { hash, stateHash }, "Undo protects removed content");
    require(editor.execute(request("undo", 2, Undo {})).accepted, "Undo restores all entity types");
    require(*editor.snapshot().project == *full.project, "Restored state is exact");
}

void testInvalidRequests()
{
    Editor editor(emptyProject(), "activation-a");
    auto r = request("invalid", 0, Apply {}); r.generation = "activation-old";
    expectError(editor.execute(r), "wrong_generation");
    r = request("invalid", 0, Apply {}); r.commandVersion = 2;
    expectError(editor.execute(r), "unsupported_command_version");
    r = request("bad/id", 0, Apply {}); expectError(editor.execute(r), "invalid_request_id");
    r = request("many", 0, Apply { std::vector<Command>(4097, SetTrackOrder {}) });
    expectError(editor.execute(r), "too_many_commands");
    r = request("utf8", 0, Apply { { SetSettings { std::string(1, '\xff') } } });
    expectError(editor.execute(r), "invalid_payload");
    auto invalid = request("nan", 0, Apply { { SetSettings { "name", 960, 48000, std::numeric_limits<double>::quiet_NaN() } } });
    const auto failed = editor.execute(invalid);
    expectError(failed, "invalid_number");
    require(editor.execute(invalid) == failed, "Even invalid NaN requests retry consistently");
    std::get<SetSettings>(std::get<Apply>(invalid.action).commands.front()).masterGainDb = std::numeric_limits<double>::infinity();
    expectError(editor.execute(invalid), "request_id_conflict");
    expectError(editor.execute(request("replace", 0, Apply { { Put<Track> { "missing", Track {}, PutMode::replace } } })), "missing_object");
    require(editor.execute(request("create", 0, createTrack())).accepted, "Valid request follows invalid inputs");
    expectError(editor.execute(request("duplicate", 1, createTrack())), "already_exists");
    auto invalidEnum = createTrack();
    std::get<Put<Track>>(invalidEnum.commands[0]).value.kind = static_cast<TrackKind>(99);
    std::get<Put<Track>>(invalidEnum.commands[0]).mode = PutMode::replace;
    auto enumRequest = request("enum", 1, invalidEnum);
    const auto enumError = editor.execute(enumRequest);
    require(!enumError.accepted, "Invalid enum is rejected");
    std::get<Put<Track>>(std::get<Apply>(enumRequest.action).commands[0]).value.kind = static_cast<TrackKind>(100);
    expectError(editor.execute(enumRequest), "request_id_conflict");
    require(editor.snapshot().revision == 1, "Rejected requests do not change revision");
    bool threw = false;
    try { Editor invalidEditor(Project {}, "activation-a"); } catch (const std::invalid_argument&) { threw = true; }
    require(threw, "Invalid initial project is rejected");
}

void testUndoGroups()
{
    Editor editor(emptyProject(), "activation-a");
    const auto original = editor.snapshot();
    const auto grouped = [&](const char* id, double gain, const char* group) {
        auto value = request(id, editor.snapshot().revision, Apply { { SetSettings { "곡", 960, 48000, gain } } });
        value.undoGroup = group; return value;
    };
    const auto first = grouped("drag-1", -1, "gesture-a");
    const auto result = editor.execute(first); require(result.accepted, "Grouped edit failed");
    const auto immutable = editor.snapshot();
    require(editor.execute(grouped("drag-2", -2, "gesture-a")).accepted, "Grouped continuation failed");
    require(editor.execute(grouped("drag-3", -3, "gesture-a")).accepted, "Grouped final value failed");
    require(editor.snapshot().revision == 3 && immutable.project->masterGainDb == -1, "Grouped edits lost revision or immutable snapshot");
    require(editor.execute(first) == result && editor.snapshot().revision == 3, "Grouped request replay applied twice");
    auto conflict = first; conflict.undoGroup = "different"; expectError(editor.execute(conflict), "request_id_conflict");
    require(editor.execute(request("undo-group", 3, Undo {})).accepted && *editor.snapshot().project == *original.project,
        "One Undo did not restore the entire continuous gesture");
    require(!editor.canUndo(), "Continuous gesture left extra Undo steps");
    require(editor.execute(request("redo-group", 4, Redo {})).accepted && editor.snapshot().project->masterGainDb == -3,
        "Redo did not restore the final gesture value");
    require(editor.execute(grouped("reuse-after-undo", -4, "gesture-a")).accepted, "Later group edit failed");
    require(editor.execute(request("undo-later", 6, Undo {})).accepted && editor.snapshot().project->masterGainDb == -3,
        "Undo/Redo did not break the previous gesture group");
    auto invalid = grouped("invalid-group", -5, "invalid group"); expectError(editor.execute(invalid), "invalid_undo_group");
    auto undoWithGroup = request("undo-with-group", 7, Undo {}); undoWithGroup.undoGroup = "gesture";
    expectError(editor.execute(undoWithGroup), "invalid_undo_group");
    require(editor.execute(grouped("new-drag", -5, "gesture-b")).accepted, "New group failed");
    const auto rejected = editor.execute(grouped("rejected-stage", -6, "gesture-b"), [](const ProjectSnapshot&) {
        return ValidationIssues { { "runtime", "unavailable", "Test rejection" } };
    });
    require(!rejected.accepted && editor.snapshot().project->masterGainDb == -5, "Rejected grouped update changed the model");
    require(editor.execute(grouped("after-rejection", -7, "gesture-b")).accepted, "Group could not continue after rejected candidate");
    require(editor.execute(request("undo-rejected-group", editor.snapshot().revision, Undo {})).accepted && editor.snapshot().project->masterGainDb == -3,
        "Rejected candidate changed the Undo baseline");
    Editor bounded(emptyProject(), "activation-a", 1, 100);
    for (int index = 0; index < 20; ++index) {
        auto item = request("long-" + std::to_string(index), bounded.snapshot().revision, Apply { { SetSettings { "곡", 960, 48000, -1.0 - index } } });
        item.undoGroup = "long-drag"; require(bounded.execute(item).accepted, "Bounded grouped edit failed");
    }
    require(bounded.execute(request("bounded-undo", 20, Undo {})).accepted && *bounded.snapshot().project == *original.project,
        "History limit removed the start of a continuous gesture");
}

void testLimitsAndGenerations()
{
    Editor editor(emptyProject(), "activation-a", 1, 10);
    require(editor.execute(request("one", 0, Apply { { Put<AudioAsset> { std::string(64, 'a'), AudioAsset { 48000, 1, { 100 } } } } })).accepted, "Content edit succeeds");
    require(editor.execute(request("two", 1, Apply { { Erase<AudioAsset> { std::string(64, 'a') } } })).accepted, "Content removal succeeds");
    require(editor.referencedContent().size() == 1, "Retained undo pins content");
    require(editor.execute(request("three", 2, Apply { { SetSettings { "new" } } })).accepted, "Third edit succeeds");
    require(editor.referencedContent().empty(), "Expired undo releases content pins");
    require(editor.execute(request("undo", 3, Undo {})).accepted, "Most recent undo remains");
    require(!editor.canUndo(), "Undo retention is bounded");
    Editor limited(emptyProject(), "activation-a", 1, 1);
    const auto r = request("one", 0, Apply { { SetSettings { "new" } } });
    const auto result = limited.execute(r);
    require(result.accepted, "First request accepted at capacity one");
    expectError(limited.execute(request("two", 1, Undo {})), "request_capacity");
    require(limited.execute(r) == result, "Ledger never evicts a retry result to admit another request");
    auto checkpoint = limited.checkpointed("activation-b");
    require(checkpoint.snapshot().project == limited.snapshot().project && checkpoint.snapshot().revision == 0
        && checkpoint.canUndo() && checkpoint.requestCount() == 0 && !checkpoint.requestCapacityReached(), "Checkpoint lost model/Undo or kept the full request ledger");
    expectError(checkpoint.execute(r), "wrong_generation");
    require(checkpoint.execute({ "undo-after-checkpoint", "activation-b", 0, Undo {} }).accepted
        && *checkpoint.snapshot().project == emptyProject(), "Undo across a checkpoint did not preserve the original model");
    bool reused = false; try { (void)limited.checkpointed("activation-a"); } catch (const std::invalid_argument&) { reused = true; }
    require(reused && limited.execute(r) == result, "Checkpoint reused a generation or modified the original ledger");
    Editor grouped(emptyProject(), "g1");
    require(grouped.execute({ "g-first", "g1", 0, Apply { { SetSettings { "first" } } }, 1, "gesture" }).accepted, "Cannot prepare checkpoint group");
    auto groupCheckpoint = grouped.checkpointed("g2");
    require(groupCheckpoint.execute({ "g-last", "g2", 0, Apply { { SetSettings { "last" } } }, 1, "gesture" }).accepted, "Cannot continue group after checkpoint");
    require(groupCheckpoint.execute({ "g-undo", "g2", 1, Undo {} }).accepted && *groupCheckpoint.snapshot().project == emptyProject(), "Checkpoint split a continuous Undo group");
    Editor replacement(*editor.snapshot().project, "activation-b");
    expectError(replacement.execute(request("late", 0, Apply {})), "wrong_generation");
}
}

int main()
{
    try {
        testPresetUndoState(); testPluginChainEdit(); testAtomicHistory(); testAllObjectCommandsAndPins(); testInvalidRequests(); testLimitsAndGenerations(); testUndoGroups();
        std::cout << checks << " editor checks passed\n"; return 0;
    } catch (const std::exception& e) {
        std::cerr << "Editor test failed after " << checks << " checks: " << e.what() << '\n'; return 1;
    }
}
