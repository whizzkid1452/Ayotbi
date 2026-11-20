#include "project/Editor.h"
#include "project/MusicDiff.h"
#include "project/ProjectDiff.h"
#include "project/TrackFolderEdit.h"
#include "project/SongForm.h"
#include "project/RoutingEdit.h"
#include "project/PluginChainEdit.h"
#include "project/RenderPlan.h"
#include "project/TrackBounce.h"
#include "project/TakeEdit.h"

#include <algorithm>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <type_traits>

using namespace ayotbi::project;

namespace {
int checks = 0;

void require(bool condition, const std::string& message)
{
    ++checks;
    if (!condition) throw std::runtime_error(message);
}

std::string serialise(const Project& project)
{
    auto result = writeProjectJson(project);
    if (auto* text = std::get_if<std::string>(&result)) return *text;
    const auto& issue = std::get<ValidationIssues>(result).front();
    throw std::runtime_error(issue.path + ": " + issue.code + ": " + issue.message);
}

void expectIssue(const Project& project, const std::string& code)
{
    const auto issues = validateProject(project);
    require(std::any_of(issues.begin(), issues.end(), [&](const auto& issue) { return issue.code == code; }), "Expected validation issue: " + code);
    require(std::holds_alternative<ValidationIssues>(writeProjectJson(project)), "Invalid state must not serialize: " + code);
}

void replace(std::string& text, const std::string& before, const std::string& after)
{
    const auto position = text.find(before);
    require(position != std::string::npos, "Missing test input token: " + before);
    text.replace(position, before.size(), after);
}

Project fixture()
{
    Project p;
    p.id = "song-a";
    p.name = "보컬과 신스";
    p.tracks.emplace("vocal", Track { "보컬", TrackKind::audio, -3.0, -0.25, false, false, { "gain-plugin", "au-plugin" } });
    p.tracks.emplace("synth", Track { "신스", TrackKind::midi, -6.0, 0.25, true, false, {} });
    p.tracks.emplace("mix", Track { "버스", TrackKind::bus, 0.0, 0.0, false, true, {} });
    p.trackOrder = { "vocal", "synth", "mix" };
    p.plugins.emplace("gain-plugin", Plugin { PluginFormat::vst3, "ayotbi.test.gain", std::string(64, 'b'), { { "gain", 0.75 } } });
    p.plugins.emplace("au-plugin", Plugin { PluginFormat::audioUnit, "aufx:gain:AYTB", std::nullopt, { { "level", 0.5 } } });
    p.assets.emplace(std::string(64, 'a'), AudioAsset { 48000, 2, { 96000 } });
    p.audioClips.emplace("vocal-clip", AudioClip { "vocal", std::string(64, 'a'), { 960 }, { 64 }, { 48000 }, { 64 }, { 128 }, -1.0 });
    p.patterns.emplace("pattern-a", Pattern { { 1920 }, { { "note-a", { { 0 }, { 480 }, 60, 100 } }, { "note-b", { { 480 }, { 960 }, 64, 127 } } } });
    p.midiClips.emplace("synth-clip", MidiClip { "synth", "pattern-a", { 1920 }, { 0 }, { 1920 } });
    p.routes.emplace("vocal-output", Route { "vocal", "mix", RouteKind::output, 0.0, false });
    p.routes.emplace("synth-output", Route { "synth", "mix", RouteKind::output, 0.0, false });
    p.routes.emplace("mix-output", Route { "mix", std::nullopt, RouteKind::output, 0.0, false });
    p.routes.emplace("vocal-send", Route { "vocal", "mix", RouteKind::send, -12.0, true });
    p.automation.emplace("pan-lane", AutomationLane { AutomationTarget::trackPan, "vocal", "", { { "pan-a", { { 0 }, 0.0 } }, { "pan-b", { { 960 }, 0.5 } } } });
    p.automation.emplace("gain-lane", AutomationLane { AutomationTarget::pluginParameter, "gain-plugin", "gain", { { "gain-a", { { 0 }, 0.3 } }, { "gain-b", { { 1920 }, 0.75 } } } });
    p.tempoMap.push_back({ "tempo-b", { 3840 }, 100.0 });
    p.timeSignatures.push_back({ "meter-b", { 7680 }, 3, 4 });
    return p;
}

void testDrumKit()
{
    const auto base = fixture();
    auto left = base;
    left.schemaVersion = drumPadProjectSchema;
    const auto hash = base.assets.begin()->first;
    left.tracks.at("synth").drumPads[36] = { hash, "킥" };
    auto right = base;
    right.schemaVersion = drumPadProjectSchema;
    right.tracks.at("synth").drumPads[38] = { hash, "스네어" };
    const auto merged = mergeProjects(base, left, right);
    require(merged.project && merged.project->tracks.at("synth").drumPads.size() == 2, "Two first pad assignments must merge");
    require(std::get<Project>(readProjectJson(serialise(*merged.project))) == *merged.project,
        "Pad notes and referenced assets did not survive reopening");

    auto conflicting = right;
    conflicting.tracks.at("synth").drumPads[36] = { hash, "클랩" };
    const auto conflict = mergeProjects(base, left, conflicting);
    require(!conflict.project && conflict.conflicts.size() == 1 && conflict.conflicts.front().path == "/tracks/synth/drumPads/36",
        "Assigning the same pad must expose the conflicting note");
    auto invalid = left;
    invalid.tracks.at("synth").drumPads[66] = { hash, "밖" };
    expectIssue(invalid, "invalid_pad_note");
    invalid = left;
    invalid.tracks.at("synth").drumPads[36].assetHash = std::string(64, 'f');
    expectIssue(invalid, "missing_asset");
    invalid = left;
    invalid.assets.at(hash).length = { std::numeric_limits<std::int64_t>::max() };
    expectIssue(invalid, "drum_kit_memory");
    invalid = left;
    invalid.schemaVersion = 12;
    expectIssue(invalid, "invalid_drum_kit");
}

void testRoundTrip()
{
    static_assert(!std::is_convertible_v<Ticks, Samples>);
    static_assert(!std::is_convertible_v<Samples, Ticks>);
    const auto original = fixture();
    require(validateProject(original).empty(), "Complete project fixture is valid");
    const auto encoded = serialise(original);
    auto result = readProjectJson(encoded);
    require(std::holds_alternative<Project>(result), "Complete project must load");
    const auto loaded = std::get<Project>(result);
    require(loaded == original, "All fields, units, orders and IDs must survive a round trip");
    require(serialise(loaded) == encoded, "Repeated serialization must be byte-identical");
    require(loaded.tracks.at("vocal").enabled && encoded.find("\"enabled\"") == std::string::npos,
        "Existing projects default to enabled tracks without changing canonical output");
    auto disabled = original;
    disabled.tracks.at("vocal").enabled = false;
    require(std::get<Project>(readProjectJson(serialise(disabled))) == disabled,
        "A disabled track did not survive saving and reopening");
    require(!loaded.tracks.at("vocal").colour && encoded.find("\"colour\"") == std::string::npos,
        "Existing projects keep position-based track colours without changing canonical output");
    auto coloured = original;
    coloured.tracks.at("vocal").colour = 7;
    require(std::get<Project>(readProjectJson(serialise(coloured))) == coloured, "A track colour did not survive saving and reopening");
    coloured.tracks.at("vocal").colour = trackColourCount;
    require(!validateProject(coloured).empty(), "A track colour outside the palette was accepted");
    require(encoded.back() == '\n' && encoded.find('\r') == std::string::npos, "Canonical text uses LF with a final newline");
    require(encoded.find("보컬과 신스") != std::string::npos, "Korean text remains UTF-8");
    require(encoded.find("\"assets\"") < encoded.find("\"audioClips\""), "Root object keys are sorted");
    auto reordered = original;
    std::reverse(reordered.trackOrder.begin(), reordered.trackOrder.end());
    require(serialise(reordered) != encoded, "Semantic track order must not be sorted away");
    std::reverse(reordered.tracks.at("vocal").pluginChain.begin(), reordered.tracks.at("vocal").pluginChain.end());
    require(std::get<Project>(readProjectJson(serialise(reordered))) == reordered, "Plugin chain order is preserved");

    auto zero = original;
    zero.masterGainDb = -0.0;
    auto positiveZero = zero;
    positiveZero.masterGainDb = 0.0;
    require(serialise(zero) == serialise(positiveZero), "Negative zero is normalized");
    auto largeTime = original;
    largeTime.audioClips.at("vocal-clip").position.value = (std::int64_t { 1 } << 53) + 3;
    largeTime.assets.begin()->second.length.value = std::numeric_limits<std::int64_t>::max();
    largeTime.audioClips.at("vocal-clip").sourceOffset.value = std::numeric_limits<std::int64_t>::max() - 48000;
    require(std::get<Project>(readProjectJson(serialise(largeTime))) == largeTime, "64-bit time values must not pass through floating point");
    auto integerInput = encoded;
    replace(integerInput, "\"masterGainDb\": 0.0", "\"masterGainDb\": 0");
    require(serialise(std::get<Project>(readProjectJson(integerInput))) == encoded, "Numeric input spelling is normalized by the typed model");

    Project empty;
    empty.id = "empty-song";
    empty.name = "빈 프로젝트";
    require(std::get<Project>(readProjectJson(serialise(empty))) == empty, "An empty project must load without devices or tracks");
}

void testInvalidState()
{
    auto p = fixture(); p.schemaVersion = latestProjectSchema + 1; expectIssue(p, "unsupported_schema");
    p = fixture(); p.id = "../escape"; expectIssue(p, "invalid_id");
    p = fixture(); p.trackOrder.pop_back(); expectIssue(p, "incomplete_track_order");
    p = fixture(); p.trackOrder.push_back("vocal"); expectIssue(p, "duplicate_track");
    p = fixture(); p.tracks.erase("vocal"); expectIssue(p, "missing_track");
    p = fixture(); p.tracks.at("vocal").pan = 1.1; expectIssue(p, "invalid_pan");
    p = fixture(); p.tracks.at("vocal").gainDb = std::numeric_limits<double>::quiet_NaN(); expectIssue(p, "invalid_number");
    p = fixture(); p.tracks.at("vocal").pluginChain.push_back("gain-plugin"); expectIssue(p, "invalid_plugin_owner");
    p = fixture(); p.plugins.at("gain-plugin").stateHash = "bad"; expectIssue(p, "invalid_hash");
    p = fixture(); p.audioClips.at("vocal-clip").trackId = "synth"; expectIssue(p, "invalid_clip_track");
    p = fixture(); p.assets.clear(); expectIssue(p, "missing_asset");
    p = fixture(); p.audioClips.at("vocal-clip").sourceOffset.value = std::numeric_limits<std::int64_t>::max(); expectIssue(p, "invalid_range");
    p = fixture(); p.audioClips.at("vocal-clip").fadeIn.value = 48000; expectIssue(p, "invalid_fade");
    p = fixture(); p.patterns.at("pattern-a").notes.at("note-a").length.value = std::numeric_limits<std::int64_t>::max(); expectIssue(p, "invalid_note_range");
    p = fixture(); p.patterns.at("pattern-a").notes.at("note-a").pitch = 128; expectIssue(p, "invalid_midi_value");
    p = fixture(); p.patterns.at("pattern-a").notes.emplace("vocal-clip", Note { { 0 }, { 1 }, 60, 90 }); expectIssue(p, "duplicate_id");
    p = fixture(); p.midiClips.at("synth-clip").patternId = "missing"; expectIssue(p, "missing_pattern");
    p = fixture(); p.tempoMap[0].position = { 1 }; expectIssue(p, "invalid_time_order");
    p = fixture(); p.tempoMap[1].bpm = 0.0; expectIssue(p, "invalid_tempo");
    p = fixture(); p.timeSignatures[0].denominator = 3; expectIssue(p, "invalid_meter");
    p = fixture(); p.routes.erase("mix-output"); expectIssue(p, "invalid_output_count");
    p = fixture(); p.routes.at("mix-output").destinationTrackId = "mix"; expectIssue(p, "routing_cycle");
    p = fixture(); p.routes.at("mix-output").destinationTrackId = "vocal"; expectIssue(p, "invalid_route_target");
    p = fixture(); p.automation.at("gain-lane").parameterId = "missing"; expectIssue(p, "missing_parameter");
    p = fixture(); p.automation.at("pan-lane").points.at("pan-b").position = { 0 }; expectIssue(p, "invalid_automation_position");
    p = fixture(); p.automation.at("pan-lane").points.at("pan-b").value = 2.0; expectIssue(p, "invalid_pan");
    p = fixture(); p.automation.at("gain-lane").points.at("gain-b").value = 2.0; expectIssue(p, "invalid_parameter");
    p = fixture(); p.masterGainDb = std::numeric_limits<double>::infinity(); expectIssue(p, "invalid_number");
    p = fixture(); p.name = std::string(1, '\xff');
    require(std::holds_alternative<ValidationIssues>(writeProjectJson(p)), "Invalid UTF-8 must not be serialized");
}

void testInvalidJson()
{
    const auto valid = serialise(fixture());
    const std::vector<std::pair<std::string, std::string>> replacements {
        { "\"schemaVersion\": 1", "\"schemaVersion\": 999" },
        { "\"ticksPerQuarter\": 960", "\"ticksPerQuarter\": 960.5" },
        { "\"sampleRateHz\": 48000", "\"sampleRateHz\": 18446744073709551615" },
        { "\"positionTicks\": 960", "\"positionTicks\": 9223372036854775808" },
        { "\"pitch\": 60", "\"pitch\": 2147483648" },
        { "\"kind\": \"audio\"", "\"kind\": \"unknown\"" },
        { "\"muted\": false", "\"muted\": 0" },
        { "\"masterGainDb\": 0.0", "\"masterGainDb\": null" },
        { "\"masterGainDb\": 0.0", "\"masterGainDb\": 0.0, \"futureField\": true" },
        { "\"masterGainDb\": 0.0", "\"masterGainDb\": 0.0, \"masterGainDb\": 6.0" },
        { "\"pitch\": 60", "\"pitch\": 60, \"pitch\": 61" }
    };
    for (const auto& [before, after] : replacements) {
        auto invalid = valid;
        replace(invalid, before, after);
        require(std::holds_alternative<ValidationIssues>(readProjectJson(invalid)), "Malformed field must not load: " + after);
    }
    for (const auto& invalid : { "", "null", "[]", "true", "{}", "{bad}", "{\"schemaVersion\":1e309}" })
        require(std::holds_alternative<ValidationIssues>(readProjectJson(invalid)), "Malformed document must fail");
    require(std::holds_alternative<ValidationIssues>(readProjectJson(std::string(70, '[') + "0" + std::string(70, ']'))), "Excessive nesting must fail");
}

void testMarkers()
{
    const auto original = fixture();
    Editor editor(original, "marker-generation");
    const TimelineMarker verse { "Verse", { 1920 } };
    const auto apply = [&](EditAction edit) {
        const auto revision = editor.snapshot().revision;
        return editor.execute({ "marker-" + std::to_string(revision), "marker-generation", revision, std::move(edit) }).accepted;
    };

    require(apply(Apply { { Put<TimelineMarker> { "verse", verse } } }), "Valid timeline marker failed");
    const auto withVerse = editor.snapshot().project;
    require(withVerse->schemaVersion == 3 && std::get<Project>(readProjectJson(serialise(*withVerse))) == *withVerse,
        "Marker did not round-trip with upgraded schema");
    const auto changes = std::get<std::vector<MusicChange>>(diffMusicProjects(original, *withVerse));
    require(changes.size() == 1 && changes.front().object.kind == MusicObjectKind::timelineMarker
        && changes.front().after.context->position == verse.position, "Marker diff lost identity or position");

    auto withChorus = original;
    withChorus.schemaVersion = 3;
    withChorus.markers.emplace("chorus", TimelineMarker { "Chorus", { 7680 } });
    const auto merged = mergeProjects(original, *withVerse, withChorus);
    require(merged.project && merged.project->markers.size() == 2 && merged.conflicts.empty(),
        "First markers on separate branches were lost or conflicted");

    require(apply(Apply { { Put<TimelineMarker> { "verse", { "Intro", { 960 } }, PutMode::replace } } })
        && editor.snapshot().project->markers.at("verse").name == "Intro", "Marker rename or position change failed");
    require(apply(Apply { { Erase<TimelineMarker> { "verse" } } }) && editor.snapshot().project->markers.empty(), "Marker deletion failed");
    require(apply(Undo {}) && apply(Undo {}) && apply(Undo {}) && *editor.snapshot().project == original, "Marker edits lost exact Undo states");

    auto invalid = *withVerse;
    invalid.markers.at("verse").position = { -1 };
    expectIssue(invalid, "invalid_marker_position");
    invalid = *withVerse;
    invalid.schemaVersion = 2;
    expectIssue(invalid, "unsupported_markers");
}

void testMusicalKey()
{
    const auto original = fixture();
    Editor editor(original, "scale-generation");
    const MusicalKey key { 2, Scale::naturalMinor };
    const auto apply = [&](EditAction edit) {
        const auto revision = editor.snapshot().revision;
        return editor.execute({ "scale-" + std::to_string(revision), "scale-generation", revision, std::move(edit) }).accepted;
    };

    require(scaleContains(key, 62) && scaleContains(key, 65) && !scaleContains(key, 66),
        "D natural minor should include D and F with F sharp outside the scale");
    require(!scaleContains(key, -1) && !scaleContains(key, 128), "Out-of-range MIDI pitches belong to no scale");
    require(apply(Apply { { SetMusicalKey { key } } }), "Setting a project key failed");
    const auto keyed = editor.snapshot().project;
    require(keyed->schemaVersion == musicalKeyProjectSchema && keyed->musicalKey == key
        && std::get<Project>(readProjectJson(serialise(*keyed))) == *keyed, "Musical key did not round-trip");
    require(std::get<Project>(readProjectJson(serialise(original))) == original, "Legacy project changed in the new reader");

    const auto changes = std::get<std::vector<MusicChange>>(diffMusicProjects(original, *keyed));
    require(changes.size() == 1 && changes.front().property == "/musicalKey", "Musical diff did not identify the project key");
    auto rename = original;
    rename.name = "renamed";
    const auto merged = mergeProjects(original, *keyed, rename);
    require(merged.project && merged.project->musicalKey == key && merged.project->name == rename.name,
        "Merging an independent edit lost the musical key");

    auto left = *keyed;
    left.musicalKey->root = 4;
    auto right = *keyed;
    right.musicalKey->scale = Scale::major;
    const auto conflict = mergeProjects(*keyed, left, right);
    require(!conflict.project && conflict.conflicts.size() == 1 && conflict.conflicts.front().path == "/musicalKey",
        "Concurrent musical keys must remain distinct choices");

    require(apply(Apply { { SetMusicalKey {} } }) && !editor.snapshot().project->musicalKey, "Clearing the project key failed");
    require(apply(Undo {}) && *editor.snapshot().project == *keyed && apply(Undo {}) && *editor.snapshot().project == original,
        "Musical key edits lost Undo states");

    auto invalid = *keyed;
    invalid.musicalKey->root = 12;
    expectIssue(invalid, "invalid_musical_root");
    invalid = *keyed;
    invalid.schemaVersion = musicalKeyProjectSchema - 1;
    expectIssue(invalid, "unsupported_musical_key");
    invalid = *keyed;
    invalid.musicalKey->scale = static_cast<Scale>(100);
    expectIssue(invalid, "invalid_scale");
}

void testTrackFolders()
{
    auto original = fixture();
    original.midiClips.at("synth-clip").position = { 960 };
    Editor editor(original, "arrangement");
    const auto apply = [&](EditAction action) {
        const auto revision = editor.snapshot().revision;
        return editor.execute({ "folder-" + std::to_string(revision), "arrangement", revision, std::move(action) }).accepted;
    };

    auto vocal = original.tracks.at("vocal");
    auto synth = original.tracks.at("synth");
    vocal.folderId = "production";
    synth.folderId = "instruments";
    require(apply(Apply { {
        Put<TrackFolder> { "production", { "Production", {}, false, true } },
        Put<TrackFolder> { "instruments", { "Instruments", "production" } },
        Put<Track> { "vocal", vocal, PutMode::replace },
        Put<Track> { "synth", synth, PutMode::replace }
    } }), "Folder hierarchy failed to commit");
    const auto grouped = editor.snapshot().project;
    require(grouped->schemaVersion == trackFolderProjectSchema && grouped->routes == original.routes
        && std::get<Project>(readProjectJson(serialise(*grouped))) == *grouped, "Saved folders changed signal routing");
    const auto rows = arrangementTrackRows(*grouped);
    require(rows.size() == 5 && rows[0].id == "production" && rows[1].id == "vocal" && rows[1].depth == 1
        && rows[2].id == "instruments" && rows[3].id == "synth" && rows[3].depth == 2 && rows[4].id == "mix",
        "Arrangement did not project the nested folder in track order");

    auto collapsed = grouped->trackFolders.at("instruments");
    collapsed.collapsed = true;
    require(apply(Apply { { Put<TrackFolder> { "instruments", collapsed, PutMode::replace } } }),
        "Nested folder did not collapse");
    require(arrangementTrackRows(*editor.snapshot().project).size() == 4, "Collapsed tracks are still visible");
    const auto selected = linkedClips(*editor.snapshot().project, "vocal-clip");
    require(selected == std::set<Id> { "vocal-clip", "synth-clip" }
        && selected == linkedClips(*editor.snapshot().project, "synth-clip"), "Folder link should include aligned tracks regardless of visibility");
    int nextId = 0;
    const auto newId = [&] { return "split-" + std::to_string(++nextId); };
    require(std::holds_alternative<ValidationIssues>(splitClipsAt(*editor.snapshot().project, selected, { 960 }, newId)),
        "Split on the starting edge must fail before changing either track");
    const auto beforeSplit = editor.snapshot().project;
    require(apply(std::get<Apply>(splitClipsAt(*beforeSplit, selected, { 1440 }, newId)))
        && editor.snapshot().project->midiClips.size() == 2 && editor.snapshot().project->audioClips.size() == 2,
        "Linked clips were not split together");
    require(apply(Undo {}) && *editor.snapshot().project == *beforeSplit, "One Undo did not restore both split clips");

    const auto edgePlan = [&](const Id& id, ClipEdge edge, double seconds) {
        return std::get<Apply>(editLinkedClipEdge(*editor.snapshot().project, id, edge, seconds));
    };
    const auto start = *clipEdgeSeconds(*beforeSplit, "vocal-clip", ClipEdge::start);
    require(apply(edgePlan("vocal-clip", ClipEdge::start, start + 0.125)), "Cannot trim linked audio and MIDI clips");
    auto trimmed = editor.snapshot().project;
    require(trimmed->audioClips.at("vocal-clip").position == trimmed->midiClips.at("synth-clip").position
        && trimmed->audioClips.at("vocal-clip").sourceOffset.value == beforeSplit->audioClips.at("vocal-clip").sourceOffset.value + 6000
        && trimmed->midiClips.at("synth-clip").sourceOffset.value > 0 && trimmed->patterns == beforeSplit->patterns,
        "Linked left trim did not keep the two recordings aligned");
    require(apply(Undo {}) && *editor.snapshot().project == *beforeSplit, "One Undo did not restore both trimmed clips");
    require(edgePlan("vocal-clip", ClipEdge::start, start - 0.1).commands.empty(),
        "Trim extended a linked MIDI take past the start of its source");
    require(apply(edgePlan("synth-clip", ClipEdge::end, *clipEdgeSeconds(*beforeSplit, "synth-clip", ClipEdge::end) - 0.125)),
        "Cannot trim from a linked MIDI take");
    require(editor.snapshot().project->audioClips.at("vocal-clip").sourceLength.value
        == beforeSplit->audioClips.at("vocal-clip").sourceLength.value - 6000, "MIDI trim did not advance the audio clip edge");
    require(apply(Undo {}) && *editor.snapshot().project == *beforeSplit, "Right trim was not one command");

    auto member = beforeSplit->audioClips.at("vocal-clip");
    member.assetHash = std::string(64, 'e');
    member.sourceOffset = {};
    member.sourceLength = { 44100 };
    member.fadeIn = {};
    auto outside = member;
    outside.position.value += 960;
    require(apply(Apply { { Put<AudioAsset> { member.assetHash, { 44100, 1, { 44100 } } },
        Put<AudioClip> { "alternate-mic", member }, Put<AudioClip> { "other-beat", outside } } }), "Cannot add mixed-rate folder take");
    const auto mixed = editor.snapshot().project;
    const double beforeFade = *clipEdgeSeconds(*mixed, "vocal-clip", ClipEdge::fadeIn);
    require(apply(edgePlan("vocal-clip", ClipEdge::fadeIn, beforeFade + 0.1)), "Cannot fade linked audio recordings");
    const auto faded = editor.snapshot().project;
    require(faded->audioClips.at("vocal-clip").fadeIn.value == mixed->audioClips.at("vocal-clip").fadeIn.value + 4800
        && faded->audioClips.at("alternate-mic").fadeIn.value == 4410 && faded->audioClips.at("other-beat") == outside
        && faded->midiClips == mixed->midiClips, "Linked fade changed the wrong beat or used a single sample rate");
    require(apply(Undo {}) && *editor.snapshot().project == *mixed, "One Undo did not restore both fade lengths");
    require(apply(Undo {}) && *editor.snapshot().project == *beforeSplit, "Cannot restore initial folder fixture");

    const auto diff = std::get<std::vector<MusicChange>>(diffMusicProjects(original, *grouped));
    require(std::ranges::any_of(diff, [](const MusicChange& change) {
        return change.object.kind == MusicObjectKind::trackFolder && change.object.id == "production"
            && change.after.context->trackIds == std::vector<Id> { "vocal", "synth" };
    }), "Music diff did not retain folder and member track identity");
    auto alternative = original;
    alternative.schemaVersion = trackFolderProjectSchema;
    alternative.trackFolders.emplace("reference", TrackFolder { "Reference" });
    const auto merged = mergeProjects(original, *grouped, alternative);
    require(merged.project && merged.conflicts.empty() && merged.project->trackFolders.size() == 3,
        "Merging independent folders lost the folder added by one branch");
    auto invalid = *grouped;
    invalid.trackFolders.at("production").parentId = "instruments";
    expectIssue(invalid, "invalid_folder_nesting");
    invalid = *grouped;
    invalid.trackFolders.erase("instruments");
    expectIssue(invalid, "missing_folder");

    require(apply(std::get<Apply>(removeTrackFolder(*beforeSplit, "production"))), "Dissolving a folder failed");
    const auto lifted = editor.snapshot().project;
    require(!lifted->tracks.at("vocal").folderId && !lifted->trackFolders.at("instruments").parentId
        && lifted->audioClips == original.audioClips && lifted->midiClips == original.midiClips && lifted->routes == original.routes,
        "Dissolving a parent lost tracks, clips or routes");
}

void testSongForm()
{
    auto original = fixture();
    original.schemaVersion = cycleTakeProjectSchema;
    original.tempoMap = { { "intro-speed", {}, 120 }, { "verse-speed", { 3840 }, 90 }, { "outro-speed", { 7200 }, 140 } };
    original.timeSignatures = { { "intro-meter", {}, 4, 4 }, { "verse-meter", { 3840 }, 7, 8 }, { "outro-meter", { 7200 }, 3, 4 } };
    original.markers = { { "intro", { "Intro", {} } }, { "verse", { "Verse", { 3840 } } }, { "outro", { "Outro", { 7200 } } } };
    auto& wide = original.audioClips.at("vocal-clip");
    wide.position = { 1920 };
    wide.sourceLength = { 288000 };
    original.assets.at(wide.assetHash).length = { 480000 };
    original.midiClips.emplace("verse-midi", MidiClip { "synth", "pattern-a", { 4200 }, {}, { 1500 } });
    original.automation.at("pan-lane").points.emplace("verse-pan", AutomationPoint { { 4200 }, -0.3 });
    original.automation.at("pan-lane").points.emplace("outro-pan", AutomationPoint { { 7800 }, 0.7 });
    TakeGroup takes;
    takes.trackId = "synth";
    takes.midiTakes.emplace("take-one", MidiClip { "synth", "pattern-a", { 4320 }, {}, { 1920 } });
    takes.midiTakes.emplace("take-two", MidiClip { "synth", "pattern-a", { 4320 }, {}, { 1920 } });
    takes.sections = { { "take-one", { 4320 }, { 5280 } }, { "take-two", { 5280 }, { 6240 } } };
    takes.captureGroup = "capture-original";
    takes.takeOrder = { "take-two", "take-one" };
    original.takeGroups.emplace("verse-takes", std::move(takes));

    const TakeRange verse { { 3840 }, { 7200 } };
    int sequence = 0;
    const auto newId = [&] { return "form-id-" + std::to_string(++sequence); };
    const auto apply = [&](SongFormAction type, Ticks at = {}) {
        Editor editor(original, "song-form");
        auto plan = planSongFormEdit(original, { type, verse, at }, newId);
        if (const auto* issues = std::get_if<ValidationIssues>(&plan)) throw std::runtime_error(issues->front().message);

        require(editor.execute({ "edit", "song-form", 0, std::get<Apply>(std::move(plan)) }).accepted, "Song form plan failed to commit");
        const auto updated = editor.snapshot().project;
        require(updated->assets == original.assets && updated->routes == original.routes && updated->tracks == original.tracks,
            "Song form edited media assets or track routing");
        require(std::get<Project>(readProjectJson(serialise(*updated))) == *updated, "Song range did not survive reopening");
        require(editor.execute({ "undo", "song-form", 1, Undo {} }).accepted && *editor.snapshot().project == original,
            "One Undo did not restore the whole arrangement");
        require(editor.execute({ "redo", "song-form", 2, Redo {} }).accepted && *editor.snapshot().project == *updated,
            "Redo changed the arrangement");
        return updated;
    };

    const auto moved = apply(SongFormAction::move);
    require(moved->markers.at("verse").position.value == 0 && moved->markers.at("intro").position.value == 3360
        && moved->markers.at("outro").position.value == 7200, "Moving a section did not reorder both sections");
    require(moved->tempoMap.front().bpm == 90 && moved->timeSignatures.front().numerator == 7
        && moved->midiClips.at("verse-midi").position.value == 360
        && moved->automation.at("pan-lane").points.at("verse-pan").position.value == 360
        && moved->takeGroups.at("verse-takes").sections.front().begin.value == 480
        && moved->takeGroups.at("verse-takes").takeOrder == std::vector<Id> { "take-two", "take-one" }
        && moved->takeGroups.at("verse-takes").captureGroup == "capture-original",
        "Move did not carry the time map, track clips, automation and take comp");

    const auto blank = apply(SongFormAction::insert);
    require(blank->markers.at("verse").position.value == 7200 && blank->markers.at("outro").position.value == 10560
        && blank->midiClips.at("verse-midi").position.value == 7560, "Blank bars did not shift all later tracks");
    require(blank->audioClips.size() == 2 && blank->audioClips.at("vocal-clip").sourceLength.value == 48000,
        "The audio clip crossing the insertion point was not sliced at the source sample");

    const auto removed = apply(SongFormAction::remove);
    require(removed->markers.at("outro").position.value == 3840 && !removed->markers.contains("verse")
        && !removed->midiClips.contains("verse-midi") && removed->takeGroups.empty()
        && !removed->automation.at("pan-lane").points.contains("verse-pan"), "Delete left objects within the removed section");
    const auto resumed = std::ranges::find_if(removed->audioClips, [](const auto& entry) { return entry.second.position.value == 3840; });
    require(resumed != removed->audioClips.end() && resumed->second.sourceOffset.value == 160064,
        "Audio after the deletion did not resume at the correct offset in the original recording");

    const auto duplicated = apply(SongFormAction::duplicate);
    const auto copy = std::ranges::find_if(duplicated->midiClips, [](const auto& entry) { return entry.second.position.value == 7560; });
    require(copy != duplicated->midiClips.end() && copy->second.patternId != "pattern-a" && duplicated->takeGroups.size() == 2
        && duplicated->patterns.at(copy->second.patternId).notes.size() == original.patterns.at("pattern-a").notes.size(),
        "Copied section did not keep editable independent MIDI and take data");
    auto changedOrder = original;
    std::ranges::reverse(changedOrder.takeGroups.at("verse-takes").takeOrder);
    const auto diff = std::get<std::vector<MusicChange>>(diffMusicProjects(original, changedOrder));
    require(std::ranges::any_of(diff, [](const MusicChange& change) {
        return change.object.kind == MusicObjectKind::takeGroup && change.property == "/takeOrder";
    }), "Music diff missed loop take ordering");
    auto renamed = original;
    renamed.name = "Rename during comp";
    const auto merged = mergeProjects(original, changedOrder, renamed);
    require(merged.project && merged.project->name == renamed.name
        && merged.project->takeGroups.at("verse-takes").takeOrder == changedOrder.takeGroups.at("verse-takes").takeOrder,
        "A merge discarded loop take order");
    changedOrder.takeGroups.at("verse-takes").takeOrder[0] = changedOrder.takeGroups.at("verse-takes").takeOrder[1];
    expectIssue(changedOrder, "invalid_take_order");
    require(std::holds_alternative<ValidationIssues>(planSongFormEdit(original, { SongFormAction::remove, { { 1 }, verse.end }, {} }, newId))
        && std::holds_alternative<ValidationIssues>(planSongFormEdit(original, { SongFormAction::move, verse, verse.end }, newId)),
        "Unsafe bar boundaries or a destination inside the selected section were accepted");
}

void testLinkedComp()
{
    auto original = fixture();
    original.schemaVersion = cycleTakeProjectSchema;
    original.tracks.emplace("backing", Track { "Backing" });
    original.routes.emplace("backing-output", Route { "backing" });
    original.trackOrder.push_back("backing");
    for (const auto& track : { Id("vocal"), Id("backing") }) {
        auto first = original.audioClips.at("vocal-clip");
        first.trackId = track;
        first.position = {};
        first.fadeIn = first.fadeOut = {};
        auto second = first;
        if (track == "backing") second.sourceLength = { 24000 };

        TakeGroup group;
        group.trackId = track;
        group.captureGroup = "linked-capture";
        group.takeOrder = { track + "-pass-1", track + "-pass-2" };
        group.audioTakes.emplace(group.takeOrder[0], first);
        group.audioTakes.emplace(group.takeOrder[1], second);
        group.sections = { { group.takeOrder[0], {}, { 1920 }, true } };
        original.takeGroups.emplace(track + "-group", std::move(group));
    }

    Editor editor(original, "linked-comp");
    const auto apply = [&](TakeEdit edit) {
        const auto revision = editor.snapshot().revision;
        auto plan = planLinkedCompEdit(*editor.snapshot().project, edit);
        if (const auto* issues = std::get_if<ValidationIssues>(&plan)) throw std::runtime_error(issues->front().message);

        return editor.execute({ "comp-" + std::to_string(revision), "linked-comp", revision, std::get<Apply>(std::move(plan)) }).accepted;
    };
    const ReplaceCompRange swipe { "vocal-group", { "vocal-pass-2", { 240 }, { 720 } } };
    require(apply(swipe), "A supported linked swipe did not commit");
    for (const auto& [id, group] : editor.snapshot().project->takeGroups) {
        (void)id;
        require(group.sections.size() == 3 && group.sections[1] == TakeSection { group.takeOrder[1], { 240 }, { 720 } },
            "Linked comp did not select the same pass and interval on each track");
    }
    require(editor.execute({ "undo-comp", "linked-comp", 1, Undo {} }).accepted && *editor.snapshot().project == original,
        "One Undo did not restore both tracks");
    require(std::holds_alternative<ValidationIssues>(planLinkedCompEdit(original,
        ReplaceCompRange { "vocal-group", { "vocal-pass-2", { 480 }, { 1200 } } })),
        "Linked swipe accepted a range missing from a shorter take");

    require(apply(UseWholeTake { "vocal-group", "vocal-pass-2" }), "Linked whole take selection failed");
    for (const auto& [id, group] : editor.snapshot().project->takeGroups) {
        (void)id;
        require(group.sections.size() == 1 && group.sections.front().takeId == group.takeOrder[1]
            && group.sections.front().end == Ticks { 960 }, "Linked whole take did not use a shared end");
    }
}

void testSidechainRouting()
{
    const auto before = fixture();
    Editor editor(before, "sidechain-fixture");
    auto plugin = before.plugins.at("gain-plugin");
    plugin.sidechainSource = "synth";
    require(editor.execute({ "connect", "sidechain-fixture", 0,
        Apply { { Put<Plugin> { "gain-plugin", plugin, PutMode::replace } } } }).accepted,
        "Connecting a VST3 sidechain did not commit");
    const auto connected = *editor.snapshot().project;
    require(connected.schemaVersion == sidechainProjectSchema
        && std::get<Project>(readProjectJson(serialise(connected))) == connected, "Sidechain did not survive a schema upgrade and round trip");

    const auto diff = std::get<std::vector<MusicChange>>(diffMusicProjects(before, connected));
    require(std::ranges::any_of(diff, [](const MusicChange& change) {
        return change.object.kind == MusicObjectKind::plugin && change.property == "/sidechainSource";
    }), "Music diff missed the sidechain key");
    auto renamed = before;
    renamed.tracks.at("synth").name = "Key";
    const auto merged = mergeProjects(before, connected, renamed);
    require(merged.project && merged.project->plugins.at("gain-plugin").sidechainSource == "synth"
        && merged.project->tracks.at("synth").name == "Key", "Merge discarded the sidechain when the source was renamed");

    require(editor.execute({ "undo-connect", "sidechain-fixture", 1, Undo {} }).accepted && *editor.snapshot().project == before,
        "Undo did not restore the pre-sidechain project");
    require(editor.execute({ "redo-connect", "sidechain-fixture", 2, Redo {} }).accepted && *editor.snapshot().project == connected,
        "Redo did not restore the sidechain");

    auto invalid = connected;
    invalid.plugins.at("gain-plugin").sidechainSource = "vocal";
    expectIssue(invalid, "routing_cycle");
    invalid.plugins.at("gain-plugin").sidechainSource = "mix";
    expectIssue(invalid, "routing_cycle");
    invalid = connected;
    invalid.plugins.at("au-plugin").sidechainSource = "synth";
    expectIssue(invalid, "invalid_sidechain_plugin");

    const auto removal = planRoutingEdit(connected, RemoveTrack { "synth" });
    require(editor.execute({ "remove-key", "sidechain-fixture", 3, std::get<Apply>(removal) }).accepted
        && !editor.snapshot().project->plugins.at("gain-plugin").sidechainSource, "Removing a key left a dangling sidechain");
    require(editor.execute({ "undo-remove-key", "sidechain-fixture", 4, Undo {} }).accepted
        && *editor.snapshot().project == connected, "Undo did not restore the deleted key and its connection");

    auto isolated = connected;
    isolated.tracks.at("mix").solo = false;
    isolated.tracks.at("vocal").solo = true;
    isolated.tracks.at("synth").muted = false;
    isolated.tracks.emplace("key-input", Track { "Key input" });
    isolated.trackOrder.push_back("key-input");
    isolated.tracks.at("synth").kind = TrackKind::bus;
    isolated.midiClips.clear();
    isolated.routes.emplace("key-input-out", Route { "key-input", "synth" });
    const auto audible = routingAudibility(isolated);
    require(audible.routes.contains("key-input-out") && !audible.routes.contains("synth-output"),
        "Isolated target lost the key signal or included the key in its audible mix");
}

void testInstrumentOutputRouting()
{
    auto original = fixture();
    original.tracks.at("synth").pluginChain = { "instrument" };
    original.plugins.emplace("instrument", Plugin { PluginFormat::vst3, "test.multiout" });
    const Route auxiliary { "synth", "mix", RouteKind::instrumentOutput, -3.0, false, InstrumentOutput { "instrument", 1 } };
    const auto connection = planRoutingEdit(original, SetRoute { "aux", auxiliary, PutMode::create });
    Editor editor(original, "instrument-output");
    require(editor.execute({ "connect", "instrument-output", 0, std::get<Apply>(connection) }).accepted, "Multi-output connection did not commit");
    const auto routed = *editor.snapshot().project;
    require(routed.schemaVersion == instrumentOutputProjectSchema && std::get<Project>(readProjectJson(serialise(routed))) == routed,
        "Multi-output route did not survive save/open");
    require(editor.execute({ "undo-output", "instrument-output", 1, Undo {} }).accepted && *editor.snapshot().project == original,
        "Undo did not remove the auxiliary output");

    auto invalid = routed;
    invalid.routes.at("aux").destinationTrackId.reset();
    expectIssue(invalid, "invalid_instrument_output_target");
    invalid = routed;
    invalid.routes.at("aux").instrumentOutput->busIndex = 0;
    expectIssue(invalid, "invalid_instrument_output_bus");
    invalid = routed;
    invalid.routes.emplace("aux-duplicate", auxiliary);
    expectIssue(invalid, "duplicate_instrument_output");

    const auto removeInstrument = planPluginChainEdit(routed, "synth", "instrument", RemovePluginFromChain {});
    Editor deleting(routed, "remove-instrument");
    require(deleting.execute({ "delete", "remove-instrument", 0, std::get<Apply>(removeInstrument) }).accepted
        && !deleting.snapshot().project->routes.contains("aux"), "Removing the instrument left an auxiliary output route");
    const auto removeBus = planRoutingEdit(routed, RemoveTrack { "mix" });
    require(std::holds_alternative<Apply>(removeBus), "Removing the destination bus left an invalid auxiliary output route");

    auto renamed = original;
    renamed.tracks.at("mix").name = "Aux Bus";
    const auto merged = mergeProjects(original, routed, renamed);
    require(merged.project && merged.project->routes.at("aux") == auxiliary && merged.project->tracks.at("mix").name == "Aux Bus",
        "Merge discarded the auxiliary output route");
    const auto solo = isolateRenderTrack(routed, "synth");
    require(!solo.routes.contains("aux") && isolateRenderTrack(routed, "mix").routes.contains("aux"),
        "Instrument and auxiliary stems were not isolated");
}

void testTrackBounce()
{
    auto source = fixture();
    const auto plan = std::get<PreFaderRender>(planPreFaderRender(source, "vocal"));
    const auto& renderedTrack = plan.project.tracks.at("vocal");
    require(plan.position == source.audioClips.at("vocal-clip").position && plan.plan.frames == 48000,
        "Bounce start and length differ from the arrangement");
    require(renderedTrack.gainDb == 0 && renderedTrack.pan == 0 && renderedTrack.solo
        && !plan.project.automation.contains("pan-lane") && plan.project.automation.contains("gain-lane")
        && plan.project.routes.at("vocal-output").destinationTrackId == std::nullopt
        && !plan.project.routes.contains("vocal-send"), "Bounce retained fader automation, output routing or sends");

    auto captured = source;
    captured.plugins.at("gain-plugin").stateHash = std::string(64, 'c');
    captured.plugins.at("au-plugin").stateHash = std::string(64, 'd');
    const RenderedTrack result { "vocal", "printed", std::string(64, 'e'), { 48000, 2, { plan.plan.frames } }, plan.position };
    const auto edit = std::get<Apply>(applyTrackBounce(source, captured, { result }));
    Editor editor(source, "bounce");
    require(editor.execute({ "execute", "bounce", 0, edit }).accepted, "Bounce did not commit");
    const auto after = editor.snapshot().project;
    require(!after->audioClips.contains("vocal-clip") && after->audioClips.at("printed").position == plan.position
        && after->tracks.at("vocal").pluginChain.empty() && after->tracks.at("vocal").gainDb == source.tracks.at("vocal").gainDb
        && after->automation.contains("pan-lane") && !after->automation.contains("gain-lane") && after->routes == source.routes,
        "Bounce lost mixer controls or kept plugins applied to the generated audio");
    require(editor.execute({ "undo-bounce", "bounce", 1, Undo {} }).accepted && *editor.snapshot().project == captured,
        "Bounce Undo lost source arrangement or opaque plugin states");
    require(editor.execute({ "redo-bounce", "bounce", 2, Redo {} }).accepted && editor.snapshot().project == after,
        "Bounce Redo did not restore generated clip");
}

void testTrackFreeze()
{
    const auto source = fixture();
    auto captured = source;
    captured.plugins.at("gain-plugin").stateHash = std::string(64, 'a');
    captured.plugins.at("au-plugin").stateHash = std::string(64, 'b');
    const RenderedTrack output { "vocal", "unused-clip-id", std::string(64, 'e'), { 48000, 2, { 48000 } }, { 960 } };
    const auto edit = std::get<Apply>(applyTrackFreeze(source, captured, output));
    Editor editor(source, "freeze");
    require(editor.execute({ "freeze", "freeze", 0, edit }).accepted, "Freeze did not commit");
    const auto frozen = editor.snapshot().project;
    require(frozen->schemaVersion == frozenTrackProjectSchema && frozen->audioClips == source.audioClips
        && frozen->midiClips == source.midiClips && frozen->plugins == captured.plugins
        && std::get<Project>(readProjectJson(serialise(*frozen))) == *frozen, "Freeze did not preserve original content across save/open");
    const auto audio = playbackClips(*frozen).audio;
    require(audio.size() == 1 && audio.begin()->second.assetHash == output.hash && audio.begin()->second.position == output.position,
        "Freeze playback did not replace the original clip by the generated WAV");

    auto originalClip = frozen->audioClips.at("vocal-clip");
    originalClip.gainDb = -5;
    const auto illegal = editor.execute({ "frozen-clip-edit", "freeze", 1,
        Apply { { Put<AudioClip> { "vocal-clip", originalClip, PutMode::replace } } } });
    require(!illegal.accepted && illegal.errors.front().code == "frozen_track", "A frozen track accepted original clip edits");

    auto track = frozen->tracks.at("vocal");
    track.gainDb = -12;
    require(editor.execute({ "freeze-fader", "freeze", 1, Apply { { Put<Track> { "vocal", track, PutMode::replace } } } }).accepted,
        "A frozen track lost mixer control");
    require(editor.execute({ "undo-fader", "freeze", 2, Undo {} }).accepted
        && editor.execute({ "undo-freeze", "freeze", 3, Undo {} }).accepted && *editor.snapshot().project == captured,
        "Undo did not restore the original track and captured state");

    const auto diff = std::get<std::vector<MusicChange>>(diffMusicProjects(source, *frozen));
    require(std::ranges::any_of(diff, [](const MusicChange& entry) {
        return entry.object.kind == MusicObjectKind::track && entry.property == "/frozen";
    }), "Music diff missed the freeze state");
    auto renamed = source;
    renamed.name = "Renamed while frozen";
    const auto merged = mergeProjects(source, *frozen, renamed);
    require(merged.project && merged.project->tracks.at("vocal").frozen == frozen->tracks.at("vocal").frozen,
        "Merge discarded the frozen playback asset");
}

void testDeepRouting()
{
    Project p;
    p.id = "large-routing";
    for (int i = 0; i < 1500; ++i) {
        const auto id = "bus-" + std::to_string(i);
        p.tracks.emplace(id, Track { id, TrackKind::bus, 0.0, 0.0, false, false, {} });
        p.trackOrder.push_back(id);
        Route route;
        route.sourceTrackId = id;
        if (i != 0) route.destinationTrackId = "bus-" + std::to_string(i - 1);
        p.routes.emplace("route-" + std::to_string(i), route);
    }
    require(validateProject(p).empty(), "A deep acyclic routing graph is valid");
    p.routes.at("route-0").destinationTrackId = "bus-1499";
    expectIssue(p, "routing_cycle");
}
}

int main()
{
    try {
        testRoundTrip();
        testDrumKit();
        testInvalidState();
        testInvalidJson();
        testMarkers();
        testMusicalKey();
        testTrackFolders();
        testSongForm();
        testLinkedComp();
        testDeepRouting();
        testSidechainRouting();
        testInstrumentOutputRouting();
        testTrackBounce();
        testTrackFreeze();
        std::cout << checks << " project checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Project test failed after " << checks << " checks: " << error.what() << '\n';
        return 1;
    }
}
