#include "project/MusicDiff.h"

#include <algorithm>
#include <iostream>
#include <stdexcept>

using namespace ayotbi::project;
namespace {
using Kind = MusicObjectKind;
using Unit = MusicUnit;
int checks = 0;

void require(bool condition, const std::string& message)
{
    ++checks;
    if (!condition) throw std::runtime_error(message);
}

Project fixture()
{
    Project project; project.id = "music"; project.name = "비교할 곡";
    for (const auto* id : { "a", "b", "m1", "m2", "bus" }) {
        Track track;
        track.name = id;
        track.kind = std::string_view(id) == "bus" ? TrackKind::bus : id[0] == 'm' ? TrackKind::midi : TrackKind::audio;
        project.tracks.emplace(id, track); project.trackOrder.emplace_back(id);
        project.routes.emplace(std::string("out-") + id, Route { id, {}, RouteKind::output });
    }
    const auto hash = std::string(64, 'a');
    project.assets.emplace(hash, AudioAsset { 48000, 1, { 48000 } });
    project.audioClips.emplace("audio", AudioClip { "a", hash, { 0 }, { 0 }, { 1000 }, { 0 }, { 0 } });
    Pattern pattern; pattern.length = { 960 };
    pattern.notes.emplace("note-a", Note { { 0 }, { 120 }, 60, 100 });
    pattern.notes.emplace("note-b", Note { { 240 }, { 120 }, 65, 100 });
    project.patterns.emplace("pattern", pattern);
    project.midiClips.emplace("midi-a", MidiClip { "m1", "pattern", { 960 }, {}, { 960 } });
    project.midiClips.emplace("midi-b", MidiClip { "m2", "pattern", { 0 }, {}, { 960 } });
    project.plugins.emplace("fx", Plugin { PluginFormat::vst3, "gain", hash, { { "gain/~/한글", 0.5 } } });
    project.plugins.emplace("fx2", Plugin { PluginFormat::vst3, "limiter", hash, {} });
    project.tracks.at("a").pluginChain = { "fx", "fx2" };
    project.automation.emplace("lane", AutomationLane { AutomationTarget::pluginParameter, "fx", "gain/~/한글",
        { { "point", { { 0 }, 0.25 } }, { "point2", { { 960 }, 0.5 } } } });
    project.tempoMap.push_back({ "tempo-late", { 1920 }, 115 });
    return project;
}

std::vector<MusicChange> compare(const Project& a, const Project& b)
{
    auto result = diffMusicProjects(a, b);
    if (const auto* issues = std::get_if<ValidationIssues>(&result))
        throw std::runtime_error("Unexpected invalid project: " + issues->front().path + " " + issues->front().message);
    return std::get<std::vector<MusicChange>>(std::move(result));
}

const MusicChange& change(const std::vector<MusicChange>& changes, Kind kind, const Id& id, const std::string& property)
{
    const auto found = std::find_if(changes.begin(), changes.end(), [&](const auto& entry) {
        return entry.object.kind == kind && entry.object.id == id && entry.property == property;
    });
    if (found == changes.end()) throw std::runtime_error("Missing change: " + id + property);
    return *found;
}

void testMusicalChanges()
{
    const auto before = fixture();
    auto after = before;
    std::swap(after.trackOrder[0], after.trackOrder[1]);
    auto& track = after.tracks.at("a"); track.gainDb = -6; track.muted = true; std::swap(track.pluginChain[0], track.pluginChain[1]);
    auto& audio = after.audioClips.at("audio"); audio.trackId = "b"; audio.position = { 240 }; audio.fadeIn = { 48 };
    after.assets.at(audio.assetHash).length = { 47999 };
    after.midiClips.at("midi-a").trackId = "m2"; after.midiClips.at("midi-a").sourceOffset = { 120 }; after.midiClips.at("midi-a").length = { 840 };
    auto& notes = after.patterns.at("pattern").notes;
    notes.at("note-a").pitch = 62; notes.at("note-a").velocity = 82; notes.erase("note-b");
    notes.emplace("note-new", Note { { 360 }, { 180 }, 70, 98 });
    auto& effect = after.plugins.at("fx"); effect.bypassed = true; effect.stateHash.reset(); effect.parameters.at("gain/~/한글") = 0.75;
    after.routes.at("out-a").destinationTrackId = "bus";
    auto& lane = after.automation.at("lane"); lane.points.at("point").value = 0.1; lane.points.at("point2").position = { 480 };
    after.tempoMap.insert(after.tempoMap.begin() + 1, { "tempo-middle", { 960 }, 130 });
    after.tempoMap.back().bpm = 114;
    after.timeSignatures.push_back({ "meter-next", { 3840 }, 3, 4 });

    const auto changes = compare(before, after);
    require(change(changes, Kind::project, "music", "/trackOrder").kind == MusicChangeKind::orderChanged, "Track order was flattened");
    require(change(changes, Kind::track, "a", "/pluginChain").kind == MusicChangeKind::orderChanged, "Plugin order lost");
    require(change(changes, Kind::track, "a", "/gainDb").after.unit == Unit::decibels, "Gain unit wrong");
    const auto& moved = change(changes, Kind::audioClip, "audio", "/positionTicks");
    require(moved.before.context->trackIds == std::vector<Id> { "a" } && moved.after.context->trackIds == std::vector<Id> { "b" }
        && moved.after.context->position == Ticks { 240 } && moved.after.unit == Unit::ticks, "Clip movement context lost");
    require(change(changes, Kind::audioClip, "audio", "/fadeInSamples").after.unit == Unit::samples, "Fade unit wrong");
    require(change(changes, Kind::audioAsset, audio.assetHash, "/lengthSamples").after.context->trackIds == std::vector<Id> { "b" }, "Asset use not linked");
    require(change(changes, Kind::midiClip, "midi-a", "/sourceOffsetTicks").after.context->patternId == "pattern", "MIDI clip lost pattern");
    const auto& pitch = change(changes, Kind::note, "note-a", "/pitch");
    require(pitch.object.parentId == "pattern" && pitch.before.unit == Unit::midiPitch && pitch.before.json == "60" && pitch.after.json == "62", "Note identity or pitch lost");
    require(pitch.before.context->trackIds == std::vector<Id> { "m1", "m2" } && pitch.after.context->trackIds == std::vector<Id> { "m2" }, "Shared pattern track context wrong");
    require(change(changes, Kind::note, "note-a", "/velocity").after.unit == Unit::midiVelocity, "Velocity unit wrong");
    const auto& removed = change(changes, Kind::note, "note-b", "");
    require(removed.kind == MusicChangeKind::removed && removed.before.json && !removed.after.json && !removed.after.context, "Note deletion misclassified");
    const auto& added = change(changes, Kind::note, "note-new", "");
    require(added.kind == MusicChangeKind::added && !added.before.json && added.after.context->position == Ticks { 360 }, "Note addition lost position");
    const auto& bypass = change(changes, Kind::plugin, "fx", "/bypassed");
    require(bypass.kind == MusicChangeKind::modified && bypass.before.json == "false" && bypass.after.json == "true" && !bypass.opaquePluginState, "Bypass default misinterpreted");
    const auto& state = change(changes, Kind::plugin, "fx", "/stateHash");
    require(state.opaquePluginState && state.before.unit == Unit::sha256 && state.after.json == "null", "Opaque state/null lost");
    const auto& parameter = change(changes, Kind::plugin, "fx", "/parameters/gain~1~0~1한글");
    require(!parameter.opaquePluginState && parameter.after.unit == Unit::normalized && parameter.after.context->pluginId == "fx", "Parameter pointer/unit wrong");
    const auto& route = change(changes, Kind::route, "out-a", "/destinationTrackId");
    require(route.before.json == "null" && route.after.context->trackIds == std::vector<Id> { "a", "bus" }, "Route endpoints/master lost");
    const auto& point = change(changes, Kind::automationPoint, "point", "/value");
    require(point.object.parentId == "lane" && point.after.unit == Unit::normalized && point.after.context->pluginId == "fx"
        && point.after.context->parameterId == "gain/~/한글", "Automation point lost lane target");
    require(change(changes, Kind::automationPoint, "point2", "/positionTicks").after.context->position == Ticks { 480 }, "Automation position lost");
    require(change(changes, Kind::tempoPoint, "tempo-middle", "").kind == MusicChangeKind::added
        && change(changes, Kind::tempoPoint, "tempo-late", "/bpm").after.unit == Unit::bpm, "Tempo used array index rather than ID");
    require(change(changes, Kind::timeSignature, "meter-next", "").after.context->position == Ticks { 3840 }, "Meter addition not identified");

    const auto reverse = compare(after, before);
    require(reverse.size() == changes.size(), "Reversed diff cardinality differs");
    for (const auto& entry : changes) {
        const auto& other = change(reverse, entry.object.kind, entry.object.id, entry.property);
        require(other.before == entry.after && other.after == entry.before && other.object == entry.object, "Reversal lost identity or context");
    }
    require(changes == compare(before, after), "Repeated diff order is unstable");
}

void testWholeObjectsAndValidation()
{
    const auto before = fixture(); auto after = before;
    after.patterns.emplace("new-pattern", Pattern { { 480 }, { { "new-note", { { 0 }, { 120 }, 60, 80 } } } });
    after.automation.erase("lane");
    auto result = compare(before, after);
    require(result.size() == 2 && change(result, Kind::pattern, "new-pattern", "").after.json->find("new-note") != std::string::npos
        && change(result, Kind::automationLane, "lane", "").before.json->find("point2") != std::string::npos, "Whole-object change omitted nested data or double counted");
    require(compare(before, before).empty(), "Equal projects reported changes");

    after = before; after.id = "foreign";
    require(std::get<ValidationIssues>(diffMusicProjects(before, after)).front().code == "project_identity_mismatch", "Different IDs accepted");
    after = before; after.trackOrder.clear();
    require(std::get<ValidationIssues>(diffMusicProjects(before, after)).front().path.starts_with("after/"), "Invalid input side lost");
}

void testAutomationUnitChange()
{
    const auto before = fixture();
    auto after = before;
    auto& lane = after.automation.at("lane");
    lane.target = AutomationTarget::trackGain; lane.targetId = "b"; lane.parameterId.clear();
    lane.points.at("point").value = -12;
    const auto changes = compare(before, after);
    const auto& point = change(changes, Kind::automationPoint, "point", "/value");
    require(point.before.unit == Unit::normalized && point.after.unit == Unit::decibels, "Retargeted automation uses one unit for two domains");
    require(point.before.context->pluginId == "fx" && !point.after.context->pluginId
        && point.after.context->trackIds == std::vector<Id> { "b" }, "Retargeted automation lost either endpoint");
}
}

int main()
{
    try {
        testMusicalChanges(); testWholeObjectsAndValidation(); testAutomationUnitChange();
        std::cout << checks << " music diff conditions passed\n"; return 0;
    } catch (const std::exception& error) {
        std::cerr << "Music diff failed after " << checks << " conditions: " << error.what() << '\n'; return 1;
    }
}
