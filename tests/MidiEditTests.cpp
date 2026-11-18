#include "project/MidiEdit.h"
#include "project/ClipSelection.h"
#include "project/ClipConsolidation.h"
#include "project/MusicDiff.h"
#include "project/ProjectDiff.h"
#include "project/TakeEdit.h"
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace ayotbi::project;
namespace {
int checks = 0;
void require(bool condition, const char* message) { ++checks; if (!condition) throw std::runtime_error(message); }
Project fixture()
{
    Project project; project.id = "song"; project.name = "Notes";
    Track track; track.kind = TrackKind::midi; track.name = "MIDI";
    project.tracks.emplace("midi", track); project.trackOrder = { "midi" }; project.routes.emplace("out", Route { "midi" });
    project.patterns.emplace("pattern", Pattern { { 3840 }, { { "a", { { 121 }, { 480 }, 60, 83 } }, { "b", { { 600 }, { 960 }, 64, 127 } } } });
    project.midiClips.emplace("clip", MidiClip { "midi", "pattern", {}, {}, { 3840 } });
    project.midiClips.emplace("linked", MidiClip { "midi", "pattern", { 3840 }, { 960 }, { 1920 } });
    require(validateProject(project).empty(), "Fixture invalid"); return project;
}
Apply plan(const Project& project, MidiEdit operation)
{
    auto result = planMidiEdit(project, operation); require(std::holds_alternative<Apply>(result), "Valid MIDI edit rejected");
    return std::get<Apply>(std::move(result));
}
void reject(const Project& project, MidiEdit operation)
{
    require(std::holds_alternative<ValidationIssues>(planMidiEdit(project, operation)), "Invalid MIDI edit accepted");
}
void testMidiConsolidation()
{
    auto source = fixture();
    source.schemaVersion = clipLoopProjectSchema;
    source.patterns.at("pattern").controls.emplace("pedal", MidiControl { { 0 }, 64, 127, 0 });
    source.midiClips.at("clip").length = { 960 };
    source.midiClips.at("clip").loop = ClipLoop<Ticks> { {}, { 1920 } };
    source.midiClips.emplace("keep", MidiClip { "midi", "pattern", { 9600 }, {}, { 960 } });
    int nextId = 0;
    const auto plan = std::get<MidiConsolidation>(planClipConsolidation(source, { "clip", "linked" },
        [&] { return "consolidated-" + std::to_string(++nextId); }));

    Editor editor(source, "consolidation");
    require(editor.execute({ "commit", "consolidation", 0, plan.edit }).accepted, "MIDI consolidation edit failed");
    const auto output = editor.snapshot().project;
    const auto& clip = output->midiClips.at(plan.resultClip);
    const auto& pattern = output->patterns.at(clip.patternId);
    require(output->midiClips.size() == 2 && output->patterns.size() == 2 && output->midiClips.at("keep").patternId == "pattern"
        && clip.length.value == 5760 && !clip.loop && pattern.notes.size() == 5 && pattern.controls.size() == 3,
        "MIDI consolidation lost repeats, expression, clip extent or the existing alias pattern");
    bool retainedRepeat = false;
    bool retainedLaterTrim = false;
    for (const auto& [id, note] : pattern.notes) {
        (void)id;
        retainedRepeat |= note.position.value == 1081 && note.length.value == 480;
        retainedLaterTrim |= note.position.value == 3840 && note.length.value == 600;
    }
    require(retainedRepeat && retainedLaterTrim, "Joined MIDI no longer matches the audible source windows");
    require(editor.execute({ "undo", "consolidation", 1, Undo {} }).accepted && *editor.snapshot().project == source,
        "MIDI consolidation could not undo as one transaction");
}

void testMidiLoopAndAlias()
{
    const auto original = fixture();
    Editor editor(original, "midi-loop");
    const auto loop = std::get<Apply>(planClipRepetition(original, "clip", 3));
    require(editor.execute({ "repeat", "midi-loop", 0, loop }).accepted, "Adding MIDI loops failed");
    const auto repeated = editor.snapshot();
    const auto expanded = arrangementClips(*repeated.project).midi;
    require(expanded.size() == 4 && expanded.at("clip/loop/7680").position.value == 7680
        && expanded.at("clip/loop/7680").sourceOffset.value == 0 && expanded.at("clip/loop/7680").length.value == 3840,
        "Arrangement did not repeat the MIDI source window");

    const auto selected = std::get<ClipClipboard>(copyClips(repeated, { "clip" }));
    const auto alias = std::get<PastedClips>(planPasteClips(*repeated.project, selected, selected.end,
        [] { return "alias"; }, MidiPasteMode::linkPattern));
    require(editor.execute({ "alias", "midi-loop", 1, alias.edit }).accepted, "MIDI linked duplication failed");
    const auto linked = editor.snapshot();
    require(linked.project->patterns.size() == original.patterns.size() && linked.project->midiClips.at("alias").patternId == "pattern"
        && linked.project->midiClips.at("alias").position.value == 11520,
        "A linked copy duplicated the pattern or ignored its playback extent");
    const auto edit = plan(*linked.project, AddMidiNote { "alias", "played-on-both", { { 120 }, { 120 }, 67, 95 } });
    require(editor.execute({ "note", "midi-loop", 2, edit }).accepted && editor.snapshot().project->patterns.at("pattern").notes.contains("played-on-both"),
        "Editing an alias did not update its shared pattern");
    require(editor.execute({ "undo-note", "midi-loop", 3, Undo {} }).accepted && *editor.snapshot().project == *linked.project,
        "Alias note failed to Undo");

    const auto split = plan(*linked.project, SplitMidiClip { "clip", "part-two", {}, {}, { 4800 } });
    require(editor.execute({ "split", "midi-loop", 4, split }).accepted, "MIDI loop could not be split");
    const auto& tail = editor.snapshot().project->midiClips.at("part-two");
    require(tail.loop->phase.value == 960 && tail.loop->length.value == 6720 && tail.patternId == "pattern",
        "MIDI split changed the loop phase or the shared pattern");
}

void testMidiCapture()
{
    const auto original = fixture();
    const Pattern recorded { { 2200 },
        { { "recorded-first", { { 100 }, { 240 }, 67, 82 } }, { "recorded-tail", { { 1950 }, { 120 }, 69, 90 } } },
        { { "recorded-pedal", { { 60 }, 64, 127, 0 } } } };
    const Apply capture { { Put<Pattern> { "recorded-pattern", recorded },
        Put<MidiClip> { "recorded-clip", { "midi", "recorded-pattern", { 3800 }, {}, recorded.length } } } };

    const auto quantized = std::get<Apply>(planMidiCapture(original, capture, { { 240 }, {} }));
    const auto& snapped = std::get<Put<Pattern>>(quantized.commands.front()).value;
    require(snapped.notes.at("recorded-first") == Note { { 40 }, { 240 }, 67, 82 }
        && snapped.controls == recorded.controls, "Capture quantization ignored the absolute grid or changed expression");
    require(std::get<Put<Pattern>>(capture.commands.front()).value == recorded, "Capture preparation changed the raw input");

    const auto trimmed = std::get<Apply>(planMidiCapture(original, capture, { {}, Id("linked") }));
    const auto& overdub = std::get<Put<Pattern>>(trimmed.commands.front());
    require(trimmed.commands.size() == 1 && overdub.id == "pattern" && overdub.mode == PutMode::replace
        && overdub.value.notes.at("recorded-first").position.value == 1020
        && overdub.value.notes.at("recorded-tail").length.value == 10
        && overdub.value.controls.at("recorded-pedal").position.value == 980,
        "Overdub failed to map a trimmed clip's source range or preserve expression");

    Editor editor(original, "recording");
    require(editor.execute({ "add", "recording", 0, trimmed }).accepted
        && editor.snapshot().project->patterns.at("pattern").notes.size() == 4
        && editor.snapshot().project->midiClips == original.midiClips
        && editor.snapshot().project->patterns.at("pattern").notes.at("a") == original.patterns.at("pattern").notes.at("a"),
        "Overdub changed existing notes or created an extra clip");
    require(editor.execute({ "undo", "recording", 1, Undo {} }).accepted && *editor.snapshot().project == original,
        "Overdub should undo in a single edit");

    const auto both = std::get<Apply>(planMidiCapture(original, capture, { { 240 }, Id("linked") }));
    require(std::get<Put<Pattern>>(both.commands.front()).value.notes.at("recorded-first").position.value == 960
        && !std::get<Put<Pattern>>(both.commands.front()).value.notes.contains("recorded-tail"),
        "Quantized overdub should discard notes beyond its clip boundary");
    require(std::holds_alternative<ValidationIssues>(planMidiCapture(original, capture, { {}, Id("missing") })),
        "A missing overdub clip should be rejected");
}

void run()
{
    const auto original = fixture(); Editor editor(original, "generation"); int request = 0;
    const auto execute = [&](EditAction action) {
        const auto result = editor.execute({ "r-" + std::to_string(++request), "generation", editor.snapshot().revision, std::move(action) });
        require(result.accepted, "Editor rejected planned MIDI edit");
    };
    const auto undo = [&] { execute(Undo {}); require(*editor.snapshot().project == original, "Undo did not restore exact notes, IDs and linked clips"); };

    const MidiControl pedal { { 240 }, 64, 127, 0 };
    const MidiControl bend { { 600 }, -1, 12000, 1 };
    execute(plan(original, SetMidiControl { "clip", "pedal", pedal, PutMode::create }));
    const auto pedalOnly = editor.snapshot().project;
    execute(plan(*pedalOnly, SetMidiControl { "clip", "bend", bend, PutMode::create }));
    const auto expression = editor.snapshot().project;
    require(expression->schemaVersion == 2 && expression->patterns.at("pattern").controls.at("bend") == bend, "Expression did not upgrade project");
    auto bendOnly = *expression;
    bendOnly.patterns.at("pattern").controls.erase("pedal");
    const auto merged = mergeProjects(original, *pedalOnly, bendOnly);
    require(merged.project == *expression && merged.conflicts.empty(), "Concurrent additions to a previously empty MIDI control map did not merge");
    const auto bytes = std::get<std::string>(writeProjectJson(*expression));
    require(std::get<Project>(readProjectJson(bytes)) == *expression, "MIDI controls did not round-trip");
    const auto changes = std::get<std::vector<MusicChange>>(diffMusicProjects(original, *expression));
    require(changes.size() == 2 && changes.front().object.kind == MusicObjectKind::midiControl, "MIDI control changes lost object identity");
    const auto slice = sliceMidiControls(expression->patterns.at("pattern"), { 480 }, { 480 });
    require(slice.size() == 2 && slice[0] == MidiControl { {}, 64, 127, 0 }
        && slice[1] == MidiControl { { 120 }, -1, 12000, 1 }, "Sliced MIDI did not chase the pedal and retain pitch bend");
    execute(plan(*expression, EraseMidiControl { "clip", "bend" }));
    require(editor.snapshot().project->patterns.at("pattern").controls.size() == 1, "MIDI control was not deleted");
    execute(Undo {});
    execute(Undo {});
    undo();
    reject(original, SetMidiControl { "clip", "invalid", { { 3840 }, 64, 127, 0 }, PutMode::create });
    reject(original, SetMidiControl { "clip", "a", pedal, PutMode::create });
    reject(original, SetMidiControl { "clip", "invalid", { {}, -1, 16384, 0 }, PutMode::create });

    auto withTakes = original;
    withTakes.midiClips.emplace("alternate", MidiClip { "midi", "pattern", { 240 }, { 240 }, { 1920 } });
    Editor takes(withTakes, "takes");
    auto created = std::get<Apply>(planTakeEdit(withTakes, CreateTakeGroup { "midi-takes", "clip", { "clip", "alternate" } }));
    require(takes.execute({ "create", "takes", 0, std::move(created) }).accepted, "MIDI take grouping failed");
    auto range = std::get<Apply>(planTakeEdit(*takes.snapshot().project,
        ReplaceCompRange { "midi-takes", { "alternate", { 480 }, { 960 } } }));
    require(takes.execute({ "range", "takes", 1, std::move(range) }).accepted, "MIDI comp edit failed");
    const auto arrangement = compileCompClips(*takes.snapshot().project);
    require(arrangement.midi.size() == 3 && arrangement.midi.at("midi-takes/comp/1") == MidiClip { "midi", "pattern", { 480 }, { 480 }, { 480 } },
        "MIDI comp changed pattern identity, timing or offset");
    auto removeLinked = plan(*takes.snapshot().project, DeleteMidiClip { "linked" });
    require(takes.execute({ "remove-linked", "takes", 2, std::move(removeLinked) }).accepted
        && takes.snapshot().project->patterns.contains("pattern"), "Deleting the last arranged clip lost a pattern used by a take");

    execute(plan(original, MoveMidiClip { "linked", "midi", { 5760 } }));
    auto relocated = original;
    relocated.midiClips.at("linked").position = { 5760 };
    require(*editor.snapshot().project == relocated, "Moving a linked clip changed its source range or pattern");
    undo();
    reject(original, MoveMidiClip { "linked", "missing-track", {} });
    reject(original, MoveMidiClip { "linked", "midi", { -1 } });
    reject(original, MoveMidiClip { "linked", "midi", { std::numeric_limits<std::int64_t>::max() } });

    execute(plan(original, TrimMidiClip { "linked", { 4080 }, { 1200 }, { 1680 } }));
    const auto trimmed = editor.snapshot().project;
    require(trimmed->patterns == original.patterns && trimmed->midiClips.at("clip") == original.midiClips.at("clip"),
        "Trim must preserve the source pattern and other linked clips");
    require(trimmed->midiClips.at("linked").sourceOffset == Ticks { 1200 }
        && trimmed->midiClips.at("linked").length == Ticks { 1680 }, "Trim changed the wrong source window");
    undo();
    reject(original, TrimMidiClip { "clip", {}, { 3700 }, { 200 } });

    const SplitMidiClip split { "clip", "split-right", "left-pattern", "right-pattern", { 480 } };
    execute(plan(original, split));
    const auto divided = editor.snapshot().project;
    require(divided->patterns.at("pattern") == original.patterns.at("pattern")
        && divided->midiClips.at("linked") == original.midiClips.at("linked"), "Split changed an unrelated linked clip");
    const auto& left = divided->patterns.at("left-pattern");
    const auto& right = divided->patterns.at("right-pattern");
    require(left.notes.size() == 1 && left.notes.begin()->second == Note { { 121 }, { 359 }, 60, 83 },
        "Left split did not crop the crossing note");
    require(right.notes.size() == 2 && right.notes.begin()->second == Note { {}, { 121 }, 60, 83 }
        && right.notes.begin()->first != left.notes.begin()->first, "Right split must copy the crossing note with a new ID");
    require(divided->midiClips.at("split-right").position == Ticks { 480 }
        && divided->midiClips.at("split-right").length == Ticks { 3360 }, "Split changed the visible range");
    execute(plan(*divided, EraseMidiNotes { "clip", { left.notes.begin()->first } }));
    require(editor.snapshot().project->patterns.at("right-pattern") == right, "Left note edit changed the split right pattern");
    execute(Undo {});
    undo();
    reject(original, SplitMidiClip { "clip", "split-right", "left-pattern", "right-pattern", { 3840 } });
    reject(original, SplitMidiClip { "clip", "split-right", "left-pattern", "left-pattern", { 480 } });

    execute(plan(original, DeleteMidiClip { "clip" }));
    const auto oneClip = editor.snapshot().project;
    require(oneClip->patterns.contains("pattern") && !oneClip->midiClips.contains("clip"), "Delete removed a shared source pattern");
    execute(plan(*oneClip, DeleteMidiClip { "linked" }));
    require(editor.snapshot().project->patterns.empty(), "Last clip deletion left an orphan pattern");
    execute(Undo {});
    undo();

    execute(plan(original, AddMidiNote { "clip", "new-note", { { 1920 }, { 960 }, 127, 1 } }));
    require(editor.snapshot().project->patterns.at("pattern").notes.size() == 3, "Note not added");
    const auto added = editor.snapshot().project; undo(); execute(Redo {});
    require(*editor.snapshot().project == *added, "Redo changed note identity"); undo();
    auto a = original.patterns.at("pattern").notes.at("a"), b = original.patterns.at("pattern").notes.at("b");
    a.position.value += 960; b.position.value += 960; a.pitch += 12; b.pitch += 12;
    execute(plan(original, ReplaceMidiNotes { "clip", { { "a", a }, { "b", b } } }));
    const auto moved = editor.snapshot().project;
    require(moved->patterns.at("pattern").notes.at("b").position.value - moved->patterns.at("pattern").notes.at("a").position.value == 479, "Group move changed relative timing");
    require(moved->midiClips == original.midiClips && moved->midiClips.at("linked").patternId == "pattern", "Editing detached shared pattern or changed clip offsets"); undo();
    a = original.patterns.at("pattern").notes.at("a"); a.length.value = 1200; a.velocity = 37;
    execute(plan(original, ReplaceMidiNotes { "linked", { { "a", a } } }));
    require(editor.snapshot().project->patterns.at("pattern").notes.at("a").length.value == 1200 && editor.snapshot().project->patterns.at("pattern").notes.at("a").velocity == 37, "Length/velocity edit lost data"); undo();
    execute(plan(original, QuantizeMidiNotes { "clip", { "a", "b" }, { 240 } }));
    const auto quantized = editor.snapshot().project->patterns.at("pattern").notes;
    require(quantized.at("a").position.value == 240 && quantized.at("b").position.value == 720, "Nearest grid or half-up tie rule differs");
    require(quantized.at("a").length.value == 480 && quantized.at("a").velocity == 83, "Quantize changed length or velocity"); undo();

    MidiQuantizeOptions half;
    half.strengthPercent = 50;
    execute(plan(original, QuantizeMidiNotes { "clip", { "a", "b" }, { 240 }, half }));
    const auto halfSnapped = editor.snapshot().project;
    require(halfSnapped->patterns.at("pattern").notes.at("a").position.value == 181
        && halfSnapped->patterns.at("pattern").notes.at("b").position.value == 660,
        "Strength did not blend the original and snapped position");
    undo();

    auto swingSource = original;
    swingSource.patterns.at("pattern").notes.at("a").position = { 290 };
    MidiQuantizeOptions swing;
    swing.swingPercent = 75;
    const auto swung = plan(swingSource, QuantizeMidiNotes { "clip", { "a" }, { 240 }, swing });
    require(std::get<Put<Pattern>>(swung.commands.front()).value.notes.at("a").position.value == 360,
        "Swing did not move the second step of the pair");

    const auto extracted = extractMidiGroove(original.patterns.at("pattern"), { "a", "b" }, { 240 });
    require(extracted && (*extracted)[1] == -496 && (*extracted)[3] == -499,
        "Groove did not preserve the selected notes' fractional offsets");
    MidiQuantizeOptions groove;
    groove.groove = extracted;
    const auto restoredRhythm = plan(swingSource, QuantizeMidiNotes { "clip", { "a" }, { 240 }, groove });
    require(std::get<Put<Pattern>>(restoredRhythm.commands.front()).value.notes.at("a").position.value == 121,
        "Stored groove did not move the note towards the stored grid offset");

    MidiQuantizeOptions humanize;
    humanize.timingJitterPercent = 25;
    humanize.velocityJitter = 24;
    humanize.seed = 10;
    const auto preview = plan(original, QuantizeMidiNotes { "clip", { "a", "b" }, { 240 }, humanize });
    execute(plan(original, QuantizeMidiNotes { "clip", { "b", "a" }, { 240 }, humanize }));
    const auto humanized = editor.snapshot().project;
    require(humanized->patterns.at("pattern") == std::get<Put<Pattern>>(preview.commands.front()).value,
        "Preview and applied quantize disagreed on deterministic humanize");
    undo();

    execute(plan(original, EraseMidiNotes { "clip", { "a", "b" } }));
    require(editor.snapshot().project->patterns.at("pattern").notes.empty(), "Delete did not remove notes together"); undo();
    execute(plan(original, CreateMidiClip { "new-clip", "new-pattern", "midi", { 960 }, { 15360 } }));
    require(editor.snapshot().project->midiClips.at("new-clip").length.value == 15360 && editor.snapshot().project->patterns.at("new-pattern").notes.empty(), "Clip creation lost range"); undo();
    reject(original, CreateMidiClip { "clip", "other", "midi", {}, { 1 } });
    reject(original, CreateMidiClip { "new", "new", "midi", {}, { 1 } });
    reject(original, CreateMidiClip { "new", "other", "absent", {}, { 1 } });
    reject(original, CreateMidiClip { "new", "other", "midi", { std::numeric_limits<std::int64_t>::max() }, { 1 } });
    reject(original, AddMidiNote { "absent", "new", { {}, { 1 }, 60, 100 } });
    for (const auto* id : { "a", "song", "midi", "out", "tempo-initial", "meter-initial", "invalid id" })
        reject(original, AddMidiNote { "clip", id, { {}, { 1 }, 60, 100 } });
    for (const auto& note : { Note { { -1 }, { 1 }, 60, 100 }, Note { {}, {}, 60, 100 }, Note { { 3800 }, { 41 }, 60, 100 },
        Note { {}, { 1 }, -1, 100 }, Note { {}, { 1 }, 128, 100 }, Note { {}, { 1 }, 60, 0 }, Note { {}, { 1 }, 60, 128 },
        Note { { 1 }, { std::numeric_limits<std::int64_t>::max() }, 60, 100 } }) reject(original, AddMidiNote { "clip", "new", note });
    reject(original, ReplaceMidiNotes { "clip", {} }); reject(original, ReplaceMidiNotes { "clip", { { "absent", a } } });
    reject(original, EraseMidiNotes { "clip", {} }); reject(original, EraseMidiNotes { "clip", { "a", "a" } });
    reject(original, QuantizeMidiNotes { "clip", { "a" }, {} }); reject(original, QuantizeMidiNotes { "clip", { "a" }, { -1 } });
    auto boundary = original; boundary.patterns.at("pattern").notes.at("a") = { { 3700 }, { 140 }, 60, 100 };
    const auto planned = plan(boundary, QuantizeMidiNotes { "clip", { "a" }, { 240 } });
    require(std::get<Put<Pattern>>(planned.commands.front()).value.notes.at("a").position.value == 3600, "Quantize crossed the pattern boundary");
    boundary.patterns.at("pattern").length.value = std::numeric_limits<std::int64_t>::max();
    boundary.patterns.at("pattern").notes.at("a") = { { std::numeric_limits<std::int64_t>::max() - 30 }, { 20 }, 127, 127 };
    const auto huge = plan(boundary, QuantizeMidiNotes { "clip", { "a" }, { 17 } });
    require(validMidiNote(std::get<Put<Pattern>>(huge.commands.front()).value.notes.at("a"), boundary.patterns.at("pattern").length), "Quantize overflowed int64 tick range");
    const auto unchanged = editor.snapshot();
    execute(plan(*unchanged.project, ReplaceMidiNotes { "clip", { { "a", unchanged.project->patterns.at("pattern").notes.at("a") } } }));
    require(editor.snapshot().revision == unchanged.revision, "Unchanged edit created an Undo step");
}
}
int main()
{
    try { run(); testMidiCapture(); testMidiLoopAndAlias(); testMidiConsolidation(); std::cout << checks << " MIDI edit checks passed\n"; return 0; }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
