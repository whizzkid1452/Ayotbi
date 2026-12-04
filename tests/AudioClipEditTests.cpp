#include "project/AudioClipEdit.h"
#include "project/ClipSelection.h"
#include "project/ClipConsolidation.h"
#include "project/TimeGrid.h"
#include "project/MusicDiff.h"
#include "project/ProjectDiff.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace ayotbi::project;
namespace {
int checks = 0;
void require(bool condition, const char* message) { ++checks; if (!condition) throw std::runtime_error(message); }

Project fixture()
{
    Project project; project.id = "song"; project.name = "Clip edit";
    project.tracks.emplace("audio-a", Track { "A" }); project.tracks.emplace("audio-b", Track { "B" });
    project.trackOrder = { "audio-a", "audio-b" };
    project.routes.emplace("out-a", Route { "audio-a" }); project.routes.emplace("out-b", Route { "audio-b" });
    project.assets.emplace(std::string(64, 'a'), AudioAsset { 44100, 2, { 88200 } });
    project.audioClips.emplace("clip", AudioClip { "audio-a", std::string(64, 'a'), { 960 }, { 4410 }, { 44100 }, { 2205 }, { 2205 } });
    require(validateProject(project).empty(), "Fixture must be valid");
    return project;
}

Apply plan(const Project& project, const AudioClipEdit& edit)
{
    auto result = planAudioClipEdit(project, edit);
    require(std::holds_alternative<Apply>(result), "Expected valid clip edit");
    return std::get<Apply>(std::move(result));
}

void reject(const Project& project, const AudioClipEdit& edit)
{
    auto result = planAudioClipEdit(project, edit);
    require(std::holds_alternative<ValidationIssues>(result), "Invalid clip edit was accepted");
}

void testSlipClip()
{
    auto original = fixture();
    original.schemaVersion = clipLoopProjectSchema;
    auto& audio = original.audioClips.at("clip");
    audio.loop = ClipLoop<Samples> { { 200 }, { 50000 } };
    audio.sourceBpm = 100;
    auto& keys = original.tracks.emplace("keys", Track { "Keys" }).first->second;
    keys.kind = TrackKind::midi;
    original.trackOrder.push_back("keys");
    original.routes.emplace("keys-out", Route { "keys" });
    original.patterns.emplace("phrase", Pattern { { 1920 }, { { "note", { { 960 }, { 240 } } } } });
    original.midiClips.emplace("midi", MidiClip { "keys", "phrase", { 1440 }, { 240 }, { 960 },
        ClipLoop<Ticks> { { 60 }, { 2400 } } });

    require(validateProject(original).empty(), "Slip fixture must be valid");
    Editor editor(original, "slip-generation");
    const auto apply = [&](const char* request, EditAction action) {
        const auto source = editor.snapshot();
        require(editor.execute({ request, source.generation, source.revision, std::move(action) }).accepted,
            "Slip or Undo failed");
    };

    const auto range = clipSourceOffset(original, "clip");
    require(range && range->unit == ClipSourceOffset::Unit::samples && range->current == 4410 && range->maximum == 44100,
        "Audio slip range does not use the source file's sample window");
    apply("slip-audio", std::get<Apply>(planSlipClip(original, "clip", 44100)));
    auto expected = original;
    expected.audioClips.at("clip").sourceOffset = { 44100 };
    const auto afterAudio = editor.snapshot().project;
    require(afterAudio->audioClips == expected.audioClips && afterAudio->assets == original.assets,
        "Audio slip changed an asset, arrangement position, loop or fades");
    require(std::abs(audioClipSecondsAtSample(*afterAudio, afterAudio->audioClips.at("clip"), audio.playbackLength().value)
        - audioClipSecondsAtSample(original, audio, audio.playbackLength().value)) < 1e-8, "Audio slip changed the timeline end");
    apply("slip-midi", std::get<Apply>(planSlipClip(*afterAudio, "midi", 960)));
    expected.midiClips.at("midi").sourceOffset = { 960 };
    const auto afterMidi = editor.snapshot().project;
    require(afterMidi->midiClips == expected.midiClips && afterMidi->patterns == original.patterns,
        "MIDI slip changed a pattern, arrangement position or loop");

    apply("undo-midi", Undo {});
    apply("undo-audio", Undo {});
    require(*editor.snapshot().project == original, "Undo did not restore the original source offsets");
    require(std::get<Apply>(planSlipClip(original, "clip", 4410)).commands.empty(), "Unchanged offset created edit commands");
    require(std::holds_alternative<ValidationIssues>(planSlipClip(original, "clip", 44101))
        && std::holds_alternative<ValidationIssues>(planSlipClip(original, "midi", -1))
        && std::holds_alternative<ValidationIssues>(planSlipClip(original, "missing", 0)), "Invalid slip offset or ID was accepted");
    audio.warp = { { {}, {} }, { { 88200 }, { 3840 } } };
    require(!clipSourceOffset(original, "clip"), "Warped clip offered an operation that can move its timeline end");
}

void testManualWarp()
{
    auto original = fixture();
    auto& audio = original.audioClips.at("clip");
    audio.position = {};
    audio.sourceOffset = {};
    audio.sourceLength = { 88200 };
    original.tempoMap.push_back({ "slower", { 1920 }, 90.0 });
    Editor editor(original, "warp-generation");
    const std::vector<WarpAnchor> anchors {
        { { 0 }, {} }, { { 22050 }, { 960 } }, { { 47500 }, { 1920 } },
        { { 66150 }, { 2880 } }, { { 88200 }, { 3840 } }
    };
    const auto applied = editor.execute({ "warp", "warp-generation", 0, plan(original, SetAudioWarpMarkers { "clip", anchors }) });
    require(applied.accepted, "Warp edit failed");
    const auto model = editor.snapshot().project;
    const auto& clip = model->audioClips.at("clip");
    require(model->schemaVersion == manualWarpProjectSchema && model->assets == original.assets, "Warp changed the source asset");
    for (const auto& point : anchors) {
        const auto time = secondsAtTicks(*model, point.beat);
        require(std::abs(audioClipSecondsAtSample(*model, clip, point.source.value) - time) < 1e-8
            && std::abs(audioClipSampleAtSeconds(*model, clip, time) - point.source.value) < 1e-6,
            "A warp anchor drifted across the tempo change");
    }
    auto repeated = clip;
    repeated.sourceOffset = { 22050 };
    repeated.sourceLength = { 44100 };
    repeated.loop = ClipLoop<Samples> { { 4096 }, { 120000 } };
    for (int frame : { 0, 417, 25000, 44100, 88201, 119999 })
        require(std::abs(audioClipSampleAtSeconds(*model, repeated, audioClipSecondsAtSample(*model, repeated, frame)) - frame) < 1e-6,
            "Loop phase or trim offset broke warp inversion");

    require(std::get<Project>(readProjectJson(std::get<std::string>(writeProjectJson(*model)))) == *model,
        "Warp markers did not round trip");
    const auto changes = std::get<std::vector<MusicChange>>(diffMusicProjects(original, *model));
    require(std::ranges::any_of(changes, [](const auto& change) {
        return change.object.kind == MusicObjectKind::audioClip && change.object.id == "clip" && change.property == "/warp";
    }), "Music diff lost warp edits");
    auto renamed = original;
    renamed.name = "Independent edit";
    const auto merged = mergeProjects(original, *model, renamed);
    require(merged.project && merged.project->name == renamed.name && merged.project->audioClips.at("clip").warp == anchors,
        "Independent merge lost warp markers");
    auto different = *model;
    different.audioClips.at("clip").warp[2].beat = { 1900 };
    require(!mergeProjects(original, *model, different).conflicts.empty(), "Conflicting edits to the same warp map silently merged");

    require(std::holds_alternative<ValidationIssues>(planWarpMarker(*model, "clip", { 47500 }, Ticks { 2880 }))
        && std::holds_alternative<ValidationIssues>(planWarpMarker(*model, "clip", {}, Ticks { 20 })),
        "A crossed marker or moved endpoint was accepted");
    const auto move = std::get<Apply>(planWarpMarker(*model, "clip", { 47500 }, Ticks { 1910 }));
    Editor adjusted(*model, "adjusted");
    require(adjusted.execute({ "move", "adjusted", 0, move }).accepted, "Cannot move an existing warp marker");
    const auto afterMove = adjusted.snapshot().project;
    const auto& fixed = afterMove->audioClips.at("clip").warp;
    require(fixed.size() == anchors.size() && fixed[1] == anchors[1] && fixed[3] == anchors[3] && fixed[2].beat.value == 1910,
        "Moving the stroke changed its two pinned neighbours");
    const auto remove = std::get<Apply>(planWarpMarker(*afterMove, "clip", { 47500 }, std::nullopt));
    require(adjusted.execute({ "remove", "adjusted", 1, remove }).accepted
        && adjusted.snapshot().project->audioClips.at("clip").warp.size() == anchors.size() - 1, "Cannot delete a warp marker");
    const auto split = plan(*model, SplitAudioClip { "clip", "right", { 1920 } });
    Editor splitEditor(*model, "split");
    require(splitEditor.execute({ "split", "split", 0, split }).accepted, "Cannot split a warped clip");
    const auto splitModel = splitEditor.snapshot().project;
    require(splitModel->audioClips.at("clip").sourceLength.value == 47500 && splitModel->audioClips.at("right").sourceOffset.value == 47500
        && splitModel->audioClips.at("right").warp == anchors, "A split lost the warp map or source continuity");
    require(editor.execute({ "undo", "warp-generation", 1, Undo {} }).accepted && *editor.snapshot().project == original,
        "Warp undo lost original clip timing");
}

void testSampleTiming()
{
    auto original = fixture();
    original.tempoMap.push_back({ "slower", { 1920 }, 60 });
    Editor editor(original, "sample-timing");
    require(editor.execute({ "adjust", "sample-timing", 0, plan(original, AdjustAudioSample { "clip", 120.0, 7 }) }).accepted,
        "Sample timing edit failed");
    const auto source = editor.snapshot().project;
    const auto& clip = source->audioClips.at("clip");
    require(source->schemaVersion == audioSampleProjectSchema && clip.sourceBpm == 120 && clip.transposeSemitones == 7,
        "Sample timing fields did not enter the document");
    require(std::abs(audioClipSecondsAtSample(*source, clip, 22050) - 1.0) < 0.000001
        && std::abs(audioClipSecondsAtSample(*source, clip, 44100) - 2.0) < 0.000001
        && std::abs(audioClipSampleAtSeconds(*source, clip, 1.5) - 33075) < 0.000001,
        "Sample time mapping did not follow the new tempo");
    const auto split = plan(*source, SplitAudioClip { "clip", "right", { 1920 } });
    require(editor.execute({ "split", "sample-timing", 1, split }).accepted, "Tempo-aligned sample split failed");
    const auto pieces = editor.snapshot().project;
    const auto& left = pieces->audioClips.at("clip");
    const auto& right = pieces->audioClips.at("right");
    require(left.sourceLength.value == 22050 && right.sourceOffset.value == 26460 && right.sourceLength.value == 22050
        && right.sourceBpm == clip.sourceBpm && right.transposeSemitones == clip.transposeSemitones
        && std::abs(audioClipSecondsAtSample(*pieces, right, right.sourceLength.value) - 2.0) < 0.000001,
        "Split at the tempo boundary lost source continuity");
    require(editor.execute({ "undo-split", "sample-timing", 2, Undo {} }).accepted && *editor.snapshot().project == *source
        && editor.execute({ "undo-adjust", "sample-timing", 3, Undo {} }).accepted && *editor.snapshot().project == original,
        "Undo failed to restore sample timing");

    const auto changes = std::get<std::vector<MusicChange>>(diffMusicProjects(original, *source));
    require(changes.size() == 2, "Music diff lost the source tempo or pitch change");
    auto rename = original;
    rename.name = "independent name change";
    const auto merged = mergeProjects(original, *source, rename);
    require(merged.project && merged.project->name == rename.name && merged.project->audioClips.at("clip") == clip,
        "Project merge lost sample timing");
    const auto text = std::get<std::string>(writeProjectJson(*source));
    require(std::get<Project>(readProjectJson(text)) == *source, "Sample timing did not survive save/reopen");

    reject(original, AdjustAudioSample { "clip", 0.0, 0 });
    reject(original, AdjustAudioSample { "clip", {}, 49 });
}

void testAudioConsolidationPlan()
{
    auto source = fixture();
    auto& track = source.tracks.at("audio-a");
    track.gainDb = -12;
    track.pan = -0.5;
    track.pluginChain.push_back("effect");
    source.plugins.emplace("effect", Plugin { PluginFormat::vst3, "verified-test-effect" });
    auto second = source.audioClips.at("clip");
    second.position = { 4800 };
    source.audioClips.emplace("second", second);
    auto untouched = second;
    untouched.trackId = "audio-b";
    source.audioClips.emplace("untouched", untouched);

    const auto plan = std::get<AudioConsolidation>(planClipConsolidation(source, { "clip", "second" }, [] { return "consolidated"; }));
    require(plan.position.value == 960 && plan.renderPlan.frames == 144000 && plan.renderPlan.settings.bitDepth == 32,
        "Consolidation failed to retain the gap or use floating-point WAV");
    require(plan.renderProject.tracks.at("audio-a").gainDb == 0 && plan.renderProject.tracks.at("audio-a").pan == 0
        && plan.renderProject.plugins.empty() && plan.renderProject.audioClips.size() == 2,
        "Consolidation would bake a track effect, mixer setting or unselected clip");

    const auto addedHash = std::string(64, 'c');
    const auto edit = std::get<Apply>(finishAudioConsolidation(source, plan, addedHash));
    Editor editor(source, "consolidation");
    require(editor.execute({ "commit", "consolidation", 0, edit }).accepted, "Audio consolidation edit failed");
    const auto output = editor.snapshot().project;
    require(output->audioClips.size() == 2 && output->audioClips.at("consolidated").assetHash == addedHash
        && output->audioClips.at("consolidated").position.value == 960
        && output->audioClips.at("untouched") == untouched && output->tracks.at("audio-a") == track,
        "Audio consolidation changed unselected clips or track settings");
    require(editor.execute({ "undo", "consolidation", 1, Undo {} }).accepted && *editor.snapshot().project == source,
        "Audio consolidation could not undo as one transaction");
    require(std::holds_alternative<ValidationIssues>(planClipConsolidation(source, { "clip", "untouched" }, [] { return "unused"; })),
        "Audio consolidation accepted clips on different tracks");
}

void testAudioClipLoop()
{
    const auto original = fixture();
    Editor editor(original, "audio-loop");
    auto loop = std::get<Apply>(planClipRepetition(original, "clip", 3));
    require(editor.execute({ "repeat", "audio-loop", 0, loop }).accepted, "Audio loop transaction failed");
    const auto repeated = editor.snapshot();
    const auto& clip = repeated.project->audioClips.at("clip");
    require(repeated.project->schemaVersion == clipLoopProjectSchema && clip.playbackLength().value == 132300
        && clip.sourceLength.value == 44100 && clip.sourceOffset.value == 4410, "Audio loop altered its original source window");
    require(std::abs(audioClipSecondsAtSample(*repeated.project, clip, clip.playbackLength().value) - 3.5) < 0.000001,
        "Audio clip length did not include the repeats");

    const auto split = plan(*repeated.project, SplitAudioClip { "clip", "second", { 3360 } });
    require(editor.execute({ "split", "audio-loop", 1, split }).accepted, "Splitting on a repeated clip failed");
    const auto divided = editor.snapshot();
    const auto& first = divided.project->audioClips.at("clip");
    const auto& second = divided.project->audioClips.at("second");
    require(first.playbackLength().value == 55125 && first.fadeOut.value == 0 && second.playbackLength().value == 77175
        && second.loop->phase.value == 11025 && second.sourceOffset == clip.sourceOffset && second.fadeIn.value == 0,
        "Splitting repeated audio lost source continuity or outer fades");
    const auto bytes = std::get<std::string>(writeProjectJson(*divided.project));
    require(std::get<Project>(readProjectJson(bytes)) == *divided.project, "Audio loop did not survive save and reopen");
    require(editor.execute({ "undo-split", "audio-loop", 2, Undo {} }).accepted && *editor.snapshot().project == *repeated.project
        && editor.execute({ "undo-loop", "audio-loop", 3, Undo {} }).accepted && *editor.snapshot().project == original,
        "Audio loop edits lost their Undo states");
}

void run()
{
    const auto original = fixture();
    Editor editor(original, "activation");
    int request = 0;
    const auto execute = [&](EditAction action) {
        const auto result = editor.execute({ "request-" + std::to_string(++request), "activation", editor.snapshot().revision, std::move(action) });
        require(result.accepted, "Planned edit was rejected by the editor");
    };
    execute(plan(original, MoveAudioClip { "clip", "audio-b", { 1920 } }));
    require(editor.snapshot().project->audioClips.at("clip").trackId == "audio-b", "Move did not change the track");
    require(editor.snapshot().project->audioClips.at("clip").sourceOffset.value == 4410, "Move changed the source range");
    execute(Undo {}); require(*editor.snapshot().project == original, "Move must undo exactly");
    execute(plan(original, SplitAudioClip { "clip", "right", { 1920 } }));
    const auto split = editor.snapshot().project;
    const auto& left = split->audioClips.at("clip"); const auto& right = split->audioClips.at("right");
    require(left.sourceLength.value == 22050 && right.sourceLength.value == 22050, "Split must use the original 44.1kHz sample rate");
    require(right.sourceOffset.value == left.sourceOffset.value + left.sourceLength.value, "Split source ranges must be contiguous");
    require(left.fadeIn.value == 2205 && left.fadeOut.value == 0 && right.fadeIn.value == 0 && right.fadeOut.value == 2205, "Split must preserve only outer fades");
    require(split->assets == original.assets, "Split must preserve the original asset");
    execute(Undo {}); require(*editor.snapshot().project == original, "Both split clips must undo together");
    execute(Redo {}); require(*editor.snapshot().project == *split, "Split Redo must restore stable IDs");
    execute(Undo {});
    execute(plan(original, TrimAudioClip { "clip", { 1200 }, { 8820 }, { 1000 } }));
    const auto trimmed = editor.snapshot().project->audioClips.at("clip");
    require(trimmed.sourceLength.value == 1000 && trimmed.sourceOffset.value == 8820, "Trim must keep explicit sample units");
    require(trimmed.fadeIn.value + trimmed.fadeOut.value <= 1000, "Trim must fit existing fades into the new range");
    execute(Undo {}); require(*editor.snapshot().project == original, "Trim must undo exactly");
    execute(plan(original, FadeAudioClip { "clip", { 4410 }, { 8820 } }));
    require(editor.snapshot().project->audioClips.at("clip").fadeOut.value == 8820, "Fade lengths must reach the model");
    execute(Undo {}); require(*editor.snapshot().project == original, "Fade edit must undo exactly");
    execute(plan(original, GainAudioClip { "clip", -12 }));
    require(editor.snapshot().project->audioClips.at("clip").gainDb == -12, "Clip gain edit did not reach the model");
    execute(Undo {});
    require(*editor.snapshot().project == original, "Clip gain Undo must restore the source clip");
    reject(original, GainAudioClip { "clip", 7 });
    reject(original, GainAudioClip { "clip", std::numeric_limits<double>::quiet_NaN() });

    auto overlap = original;
    const auto rightHash = std::string(64, 'b');
    overlap.assets.emplace(rightHash, AudioAsset { 48000, 1, { 48000 } });
    overlap.audioClips.emplace("next", AudioClip { "audio-a", rightHash, { 1920 }, { 0 }, { 48000 }, { 0 }, { 1200 } });
    Editor crossfadeEditor(overlap, "crossfade");
    auto crossfade = planAudioCrossfade(overlap, "next", "clip");
    require(std::holds_alternative<Apply>(crossfade), "Crossfade must accept either selection order");
    require(crossfadeEditor.execute({ "apply", "crossfade", 0, std::get<Apply>(std::move(crossfade)) }).accepted,
        "Crossfade must commit both clips together");
    const auto faded = crossfadeEditor.snapshot().project;
    require(faded->audioClips.at("clip").fadeOut.value == 22050 && faded->audioClips.at("next").fadeIn.value == 24000,
        "The same timeline overlap must use each source sample rate");
    require(faded->audioClips.at("clip").fadeIn.value == 2205 && faded->audioClips.at("next").fadeOut.value == 1200,
        "Crossfade must preserve the outer fades");
    require(crossfadeEditor.execute({ "undo", "crossfade", 1, Undo {} }).accepted
        && *crossfadeEditor.snapshot().project == overlap, "One Undo must restore both clips");
    overlap.audioClips.at("next").position = { 2880 };
    require(std::holds_alternative<ValidationIssues>(planAudioCrossfade(overlap, "clip", "next")),
        "Touching clip edges have no crossfade overlap");

    reject(original, MoveAudioClip { "missing", "audio-a", { 0 } });
    reject(original, MoveAudioClip { "clip", "missing", { 0 } });
    reject(original, MoveAudioClip { "clip", "audio-a", { -1 } });
    reject(original, TrimAudioClip { "clip", { 0 }, { -1 }, { 1 } });
    reject(original, TrimAudioClip { "clip", { 0 }, { 0 }, { 0 } });
    reject(original, TrimAudioClip { "clip", { 0 }, { 88200 }, { 1 } });
    reject(original, TrimAudioClip { "clip", { 0 }, { 1 }, { std::numeric_limits<std::int64_t>::max() } });
    reject(original, SplitAudioClip { "clip", "clip", { 1920 } });
    reject(original, SplitAudioClip { "clip", "right", { 960 } });
    reject(original, SplitAudioClip { "clip", "right", { 2880 } });
    reject(original, SplitAudioClip { "clip", "right", { std::numeric_limits<std::int64_t>::max() } });
    reject(original, FadeAudioClip { "clip", { -1 }, { 0 } });
    reject(original, FadeAudioClip { "clip", { 44100 }, { 1 } });
    require(gridStep(original, GridDivision::sixteenth) == Ticks { 240 }
        && gridStep(original, GridDivision::bar) == Ticks { 3840 }, "Grid uses the project tick resolution");
    require(gridStep(original, GridDivision::off) == Ticks { 0 }
        && snapTicks({ 359 }, { 0 }) == Ticks { 359 }, "Disabling snap preserves the requested tick");
    require(snapTicks({ 359 }, { 240 }) == Ticks { 240 } && snapTicks({ 360 }, { 240 }) == Ticks { 480 }
        && snapTicks({ -360 }, { 240 }) == Ticks { -480 }, "Nearest grid is symmetric with ties away from zero");
    auto oddResolution = original;
    oddResolution.ticksPerQuarter = 961;
    require(!gridStep(oddResolution, GridDivision::sixteenth) && gridStep(oddResolution, GridDivision::quarter) == Ticks { 961 },
        "An unavailable subdivision must not alter the project tick resolution");

    require(std::holds_alternative<ValidationIssues>(planTempoEdit(original, 301))
        && std::holds_alternative<ValidationIssues>(planTempoEdit(original, std::numeric_limits<double>::quiet_NaN())),
        "Tempo edit rejects values outside the host range");
    execute(std::get<Apply>(planTempoEdit(original, 60)));
    const auto atNewTempo = editor.snapshot().project;
    require(atNewTempo->audioClips == original.audioClips && atNewTempo->assets == original.assets
        && secondsAtTicks(*atNewTempo, { 960 }) == 1.0, "Tempo moves audio by beats while preserving the source range");
    execute(Undo {});
    require(*editor.snapshot().project == original, "Tempo Undo restores the time map and source clips");

    auto tempo = original;
    tempo.tempoMap.push_back({ "tempo-b", { 1920 }, 60 });
    require(std::abs(secondsAtTicks(tempo, { 3840 }) - 3) < 0.000001, "Tempo-aware time conversion is incorrect");
    require(ticksAtSeconds(tempo, 3) == Ticks { 3840 }, "Inverse tempo conversion is incorrect");
    require(!ticksAtSeconds(tempo, -1) && !ticksAtSeconds(tempo, std::numeric_limits<double>::infinity()), "Time conversion must reject invalid seconds");
    require(!ticksAtSeconds(tempo, 1e300), "Time conversion must reject overflow");
    require(std::isnan(secondsAtTicks(tempo, { -1 })), "Negative ticks must not become a valid time");
}

void testDropClips()
{
    auto original = fixture();
    original.tracks.emplace("midi", Track { "Keys", TrackKind::midi });
    original.trackOrder.push_back("midi");
    original.routes.emplace("midi-out", Route { "midi", {} });
    original.patterns.emplace("pattern", Pattern { { 960 }, { { "note", { { 0 }, { 240 }, 64, 90 } } } });
    original.midiClips.emplace("keys", MidiClip { "midi", "pattern", { 1920 }, {}, { 960 } });

    const std::vector<ClipMove> moves { { "clip", "audio-a", { 2880 } }, { "keys", "midi", { 3840 } } };
    int id = 0;
    const auto newId = [&] { return "drop-" + std::to_string(++id); };

    auto drop = std::get<DroppedClips>(planDropClips(original, moves, ClipTrackInsertion {}, false, newId));
    Editor editor(original, "drop");
    require(editor.execute({ "apply", "drop", 0, drop.edit }).accepted, "A mixed selection must move in one edit");
    const auto moved = editor.snapshot().project;
    const auto& audio = moved->audioClips.at("clip");
    const auto& midi = moved->midiClips.at("keys");
    require(audio.trackId == moved->trackOrder.at(3) && midi.trackId == moved->trackOrder.at(4)
        && moved->tracks.at(midi.trackId).kind == TrackKind::midi, "New tracks must keep source kind and order");
    auto expectedAudio = original.audioClips.at("clip");
    expectedAudio.trackId = audio.trackId;
    expectedAudio.position = { 2880 };
    require(audio == expectedAudio && midi.patternId == "pattern" && midi.position == Ticks { 3840 },
        "Moving must preserve clip contents and pattern references");
    require(moved->routes.size() == 5 && editor.execute({ "undo", "drop", 1, Undo {} }).accepted
        && *editor.snapshot().project == original, "One Undo must restore the original tracks, routes and clips");
    require(editor.execute({ "redo", "drop", 2, Redo {} }).accepted && *editor.snapshot().project == *moved,
        "Redo must retain the new IDs and positions");
    require(std::get<Project>(readProjectJson(std::get<std::string>(writeProjectJson(*moved)))) == *moved,
        "New tracks and placements must survive a project round trip");

    auto copy = std::get<DroppedClips>(planDropClips(original, moves, ClipTrackInsertion { "audio-b", {} }, true, newId));
    Editor copied(original, "copy");
    require(copied.execute({ "apply", "copy", 0, copy.edit }).accepted, "The selection must copy onto new inserted tracks");
    const auto duplicated = copied.snapshot().project;
    const auto& copiedAudio = duplicated->audioClips.at(copy.copies.at("clip"));
    const auto& copiedMidi = duplicated->midiClips.at(copy.copies.at("keys"));
    require(duplicated->trackOrder.at(1) == copiedAudio.trackId && duplicated->trackOrder.at(2) == copiedMidi.trackId
        && duplicated->audioClips.at("clip") == original.audioClips.at("clip")
        && copiedAudio.assetHash == audio.assetHash, "Audio copy must share media and keep the source");
    require(copiedMidi.patternId != "pattern" && duplicated->patterns.at(copiedMidi.patternId).notes.begin()->first != "note"
        && duplicated->patterns.at(copiedMidi.patternId).notes.begin()->second == original.patterns.at("pattern").notes.at("note"),
        "A copied MIDI clip must have independent pattern and event identifiers");

    auto invalid = moves;
    invalid[1].trackId = "audio-a";
    require(std::holds_alternative<ValidationIssues>(planDropClips(original, invalid, {}, false, newId)),
        "Mixed incompatible destinations must reject the whole selection");
    const std::vector<ClipMove> unchanged { { "clip", "audio-a", { 960 } } };
    require(std::get<DroppedClips>(planDropClips(original, unchanged, {}, false, newId)).edit.commands.empty(),
        "An unchanged placement must not emit an edit");
}
}


int main()
{
    try { run(); testSlipClip(); testManualWarp(); testSampleTiming(); testAudioClipLoop(); testAudioConsolidationPlan(); testDropClips(); std::cout << checks << " clip edit checks passed\n"; return 0; }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
