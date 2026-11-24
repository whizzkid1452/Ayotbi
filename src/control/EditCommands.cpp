#include "EditCommands.h"

#include "project/AudioClipEdit.h"
#include "project/AutomationEdit.h"
#include "project/ClipSelection.h"
#include "project/MidiEdit.h"
#include "project/PluginChainEdit.h"
#include "project/RoutingEdit.h"
#include "project/TakeEdit.h"
#include "project/TimeGrid.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace ayotbi::control {
namespace {

using namespace project;
using Json = nlohmann::json;
using Plan = std::variant<Apply, ValidationIssues>;

template <typename Integer>
Integer decimal(const Json& value)
{
    const auto& text = value.get_ref<const std::string&>();
    Integer result {};
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), result);
    if (parsed.ec != std::errc {} || parsed.ptr != text.data() + text.size() || std::to_string(result) != text)
        throw std::invalid_argument("Expected a canonical decimal integer string");
    return result;
}

struct Arguments {
    const Json& json;

    std::string text(const char* key) const { return json.at(key).get<std::string>(); }
    bool boolean(const char* key) const { return json.at(key).get<bool>(); }
    double number(const char* key) const
    {
        const auto& value = json.at(key);
        if (!value.is_number() || !std::isfinite(value.get<double>()))
            throw std::invalid_argument(std::string(key) + " must be a finite number");
        return value.get<double>();
    }
    int integer(const char* key) const
    {
        const auto& value = json.at(key);
        const auto result = number(key);
        if (!value.is_number_integer() || result < std::numeric_limits<int>::min() || result > std::numeric_limits<int>::max())
            throw std::invalid_argument(std::string(key) + " must be a 32-bit integer");
        return static_cast<int>(result);
    }
    Ticks ticks(const char* key) const { return { decimal<std::int64_t>(json.at(key)) }; }
    Samples samples(const char* key) const { return { decimal<std::int64_t>(json.at(key)) }; }
    std::vector<Id> ids(const char* key) const { return json.at(key).get<std::vector<Id>>(); }
};

struct Parameter {
    const char* name;
    const char* type;
    const char* unit = "";
};

struct CommandDefinition {
    const char* name;
    const char* description;
    std::vector<Parameter> parameters;
    Plan (*plan)(const Project&, const Arguments&, const EditServices&);
};

template <typename Value>
Apply replace(const Id& id, Value value)
{
    return { { Put<Value> { id, std::move(value), PutMode::replace } } };
}

Track trackFor(const Project& p, const Id& id)
{
    const auto found = p.tracks.find(id);
    if (found == p.tracks.end()) throw std::invalid_argument("Unknown track ID");
    return found->second;
}

bool instrumentRole(const EditServices& services, const std::string& identity)
{
    const auto role = services.isInstrument(identity);
    if (!role) throw std::invalid_argument("Plug-in identity is missing from the registered catalogue");
    return *role;
}

Plan planPluginMove(const Project& p, const Arguments& args, const EditServices& services, PluginChainDirection direction)
{
    const auto trackId = args.text("trackId");
    const auto pluginId = args.text("pluginId");
    const auto track = trackFor(p, trackId);
    const auto adjacent = adjacentPlugin(track, pluginId, direction);
    const auto plugin = p.plugins.find(pluginId);
    if (plugin == p.plugins.end() || !adjacent || instrumentRole(services, plugin->second.identifier)
        || instrumentRole(services, p.plugins.at(*adjacent).identifier))
        return ValidationIssues { { "pluginId", "plugin_move_unavailable", "Only adjacent audio effects may be reordered" } };

    return planPluginChainEdit(p, trackId, pluginId, MovePluginInChain { direction });
}

AutomationTarget automationTarget(std::string_view name)
{
    if (name == "trackGain") return AutomationTarget::trackGain;
    if (name == "trackPan") return AutomationTarget::trackPan;
    if (name == "pluginParameter") return AutomationTarget::pluginParameter;
    throw std::invalid_argument("Unknown automation target");
}

std::map<Id, AutomationPoint> automationPoints(const Json& input)
{
    std::map<Id, AutomationPoint> result;
    for (const auto& [id, point] : input.items()) {
        if (!point.is_object() || point.size() != 2) throw std::invalid_argument("Expected positionTicks and value");
        const Arguments fields { point };
        result.emplace(id, AutomationPoint { fields.ticks("positionTicks"), fields.number("value") });
    }
    return result;
}

const auto& definitions()
{
    static const std::vector<CommandDefinition> commands {
        { "track.create", "Create an audio, MIDI or bus track", { { "name", "string" }, { "kind", "string" } },
            [](const Project& p, const Arguments& a, const EditServices& services) -> Plan {
                const auto kind = a.text("kind");
                if (kind == "bus") return planRoutingEdit(p, CreateBus { services.newId(), services.newId(), a.text("name") });
                if (kind != "audio" && kind != "midi") throw std::invalid_argument("Track kind must be audio, midi or bus");
                const auto track = services.newId();
                auto order = p.trackOrder;
                order.push_back(track);
                Track model;
                model.name = a.text("name");
                model.kind = kind == "audio" ? TrackKind::audio : TrackKind::midi;
                return Apply { { Put<Track> { track, std::move(model) },
                    Put<Route> { services.newId(), Route { track, std::nullopt } }, SetTrackOrder { std::move(order) } } };
            } },
        { "track.rename", "Rename a track", { { "trackId", "string" }, { "name", "string" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan {
                const auto id = a.text("trackId");
                auto track = trackFor(p, id);
                track.name = a.text("name");
                return replace(id, std::move(track));
            } },
        { "track.set_order", "Set the order of all tracks", { { "trackIds", "array" } },
            [](const Project&, const Arguments& a, const EditServices&) -> Plan { return Apply { { SetTrackOrder { a.ids("trackIds") } } }; } },
        { "track.remove", "Remove a track and its dependent arrangement objects", { { "trackId", "string" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan { return planRoutingEdit(p, RemoveTrack { a.text("trackId") }); } },
        { "track.set_gain", "Set a track's absolute gain", { { "trackId", "string" }, { "gainDb", "number", "dB" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan {
                const auto id = a.text("trackId");
                auto track = trackFor(p, id);
                track.gainDb = a.number("gainDb");
                if (track.gainDb < -60 || track.gainDb > 6) throw std::invalid_argument("Gain must be between -60 and 6 dB");
                return replace(id, std::move(track));
            } },
        { "track.set_pan", "Set a track's pan from -1 to 1", { { "trackId", "string" }, { "pan", "number" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan {
                const auto id = a.text("trackId");
                auto track = trackFor(p, id);
                track.pan = a.number("pan");
                return replace(id, std::move(track));
            } },
        { "track.set_mute", "Set whether a track is muted", { { "trackId", "string" }, { "muted", "boolean" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan {
                const auto id = a.text("trackId");
                auto track = trackFor(p, id);
                track.muted = a.boolean("muted");
                return replace(id, std::move(track));
            } },
        { "track.set_solo", "Set whether a track is soloed", { { "trackId", "string" }, { "solo", "boolean" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan {
                const auto id = a.text("trackId");
                auto track = trackFor(p, id);
                track.solo = a.boolean("solo");
                return replace(id, std::move(track));
            } },
        { "mixer.set_master_gain", "Set absolute master gain", { { "gainDb", "number", "dB" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan {
                const auto gain = a.number("gainDb");
                if (gain < -60 || gain > 6) throw std::invalid_argument("Gain must be between -60 and 6 dB");
                return Apply { { SetSettings { p.name, p.ticksPerQuarter, p.sampleRateHz, gain } } };
            } },
        { "clips.remove", "Delete audio or MIDI clips", { { "clipIds", "array" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan {
                const auto ids = a.ids("clipIds");
                return planDeleteClips(p, { ids.begin(), ids.end() });
            } },
        { "clips.duplicate", "Duplicate audio or MIDI clips at a tick", { { "clipIds", "array" }, { "positionTicks", "string", "ticks" } },
            [](const Project& p, const Arguments& a, const EditServices& services) -> Plan {
                const auto ids = a.ids("clipIds");
                auto source = std::make_shared<const Project>(p);
                auto copied = copyClips({ std::move(source), {}, 0 }, { ids.begin(), ids.end() });
                if (const auto* errors = std::get_if<ValidationIssues>(&copied)) return *errors;
                auto pasted = planPasteClips(p, std::get<ClipClipboard>(copied), a.ticks("positionTicks"), services.newId);
                if (const auto* errors = std::get_if<ValidationIssues>(&pasted)) return *errors;
                return std::get<PastedClips>(std::move(pasted)).edit;
            } },
        { "audio.move", "Move an audio clip", { { "clipId", "string" }, { "trackId", "string" }, { "positionTicks", "string", "ticks" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan { return planAudioClipEdit(p, MoveAudioClip { a.text("clipId"), a.text("trackId"), a.ticks("positionTicks") }); } },
        { "audio.trim", "Trim the source range of an audio clip", { { "clipId", "string" }, { "positionTicks", "string", "ticks" }, { "sourceOffsetSamples", "string", "samples" }, { "sourceLengthSamples", "string", "samples" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan { return planAudioClipEdit(p, TrimAudioClip { a.text("clipId"), a.ticks("positionTicks"), a.samples("sourceOffsetSamples"), a.samples("sourceLengthSamples") }); } },
        { "audio.split", "Split an audio clip at a project tick", { { "clipId", "string" }, { "positionTicks", "string", "ticks" } },
            [](const Project& p, const Arguments& a, const EditServices& services) -> Plan { return planAudioClipEdit(p, SplitAudioClip { a.text("clipId"), services.newId(), a.ticks("positionTicks") }); } },
        { "audio.set_fades", "Set audio clip fades", { { "clipId", "string" }, { "fadeInSamples", "string", "samples" }, { "fadeOutSamples", "string", "samples" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan { return planAudioClipEdit(p, FadeAudioClip { a.text("clipId"), a.samples("fadeInSamples"), a.samples("fadeOutSamples") }); } },
        { "audio.set_gain", "Set absolute audio clip gain", { { "clipId", "string" }, { "gainDb", "number", "dB" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan { return planAudioClipEdit(p, GainAudioClip { a.text("clipId"), a.number("gainDb") }); } },
        { "audio.crossfade", "Add fades to two overlapping clips", { { "firstId", "string" }, { "secondId", "string" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan { return planAudioCrossfade(p, a.text("firstId"), a.text("secondId")); } },
        { "midi.create", "Create a MIDI clip and its pattern", { { "trackId", "string" }, { "positionTicks", "string", "ticks" }, { "lengthTicks", "string", "ticks" } },
            [](const Project& p, const Arguments& a, const EditServices& services) -> Plan { return planMidiEdit(p, CreateMidiClip { services.newId(), services.newId(), a.text("trackId"), a.ticks("positionTicks"), a.ticks("lengthTicks") }); } },
        { "midi.move", "Move a MIDI clip", { { "clipId", "string" }, { "trackId", "string" }, { "positionTicks", "string", "ticks" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan { return planMidiEdit(p, MoveMidiClip { a.text("clipId"), a.text("trackId"), a.ticks("positionTicks") }); } },
        { "midi.trim", "Trim a MIDI clip", { { "clipId", "string" }, { "positionTicks", "string", "ticks" }, { "sourceOffsetTicks", "string", "ticks" }, { "lengthTicks", "string", "ticks" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan { return planMidiEdit(p, TrimMidiClip { a.text("clipId"), a.ticks("positionTicks"), a.ticks("sourceOffsetTicks"), a.ticks("lengthTicks") }); } },
        { "midi.split", "Split a MIDI clip", { { "clipId", "string" }, { "positionTicks", "string", "ticks" } },
            [](const Project& p, const Arguments& a, const EditServices& services) -> Plan { return planMidiEdit(p, SplitMidiClip { a.text("clipId"), services.newId(), services.newId(), services.newId(), a.ticks("positionTicks") }); } },
        { "midi.notes_remove", "Remove notes from a MIDI clip", { { "clipId", "string" }, { "noteIds", "array" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan { return planMidiEdit(p, EraseMidiNotes { a.text("clipId"), a.ids("noteIds") }); } },
        { "midi.notes_quantize", "Quantize MIDI notes to a tick grid", { { "clipId", "string" }, { "noteIds", "array" }, { "gridTicks", "string", "ticks" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan { return planMidiEdit(p, QuantizeMidiNotes { a.text("clipId"), a.ids("noteIds"), a.ticks("gridTicks") }); } },
        { "midi.note_add", "Add a note at a pattern-relative tick", { { "clipId", "string" }, { "positionTicks", "string", "ticks" }, { "lengthTicks", "string", "ticks" }, { "pitch", "integer" }, { "velocity", "integer" } },
            [](const Project& p, const Arguments& a, const EditServices& services) -> Plan { return planMidiEdit(p, AddMidiNote { a.text("clipId"), services.newId(), { a.ticks("positionTicks"), a.ticks("lengthTicks"), a.integer("pitch"), a.integer("velocity") } }); } },
        { "midi.note_set", "Replace an existing note", { { "clipId", "string" }, { "noteId", "string" }, { "positionTicks", "string", "ticks" }, { "lengthTicks", "string", "ticks" }, { "pitch", "integer" }, { "velocity", "integer" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan { return planMidiEdit(p, ReplaceMidiNotes { a.text("clipId"), { { a.text("noteId"), { a.ticks("positionTicks"), a.ticks("lengthTicks"), a.integer("pitch"), a.integer("velocity") } } } }); } },
        { "midi.control_remove", "Remove a MIDI CC or pitch bend event", { { "clipId", "string" }, { "eventId", "string" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan { return planMidiEdit(p, EraseMidiControl { a.text("clipId"), a.text("eventId") }); } },
        { "time.tempo_set", "Add or edit a tempo change", { { "positionTicks", "string", "ticks" }, { "bpm", "number", "beats per minute" } },
            [](const Project& p, const Arguments& a, const EditServices& services) -> Plan { return planTempoEdit(p, a.number("bpm"), a.ticks("positionTicks"), services.newId()); } },
        { "time.meter_set", "Add or edit a time signature", { { "positionTicks", "string", "ticks" }, { "numerator", "integer" }, { "denominator", "integer" } },
            [](const Project& p, const Arguments& a, const EditServices& services) -> Plan { return planMeterEdit(p, a.integer("numerator"), a.integer("denominator"), a.ticks("positionTicks"), services.newId()); } },
        { "time.tempo_remove", "Remove a tempo change", { { "positionTicks", "string", "ticks" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan { return planRemoveTimePoint(p, TimeMapKind::tempo, a.ticks("positionTicks")); } },
        { "time.meter_remove", "Remove a time signature change", { { "positionTicks", "string", "ticks" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan { return planRemoveTimePoint(p, TimeMapKind::meter, a.ticks("positionTicks")); } },
        { "marker.add", "Add a timeline marker", { { "positionTicks", "string", "ticks" }, { "name", "string" } },
            [](const Project&, const Arguments& a, const EditServices& services) -> Plan { return Apply { { Put<TimelineMarker> { services.newId(), { a.text("name"), a.ticks("positionTicks") } } } }; } },
        { "marker.set", "Rename or move a timeline marker", { { "markerId", "string" }, { "positionTicks", "string", "ticks" }, { "name", "string" } },
            [](const Project&, const Arguments& a, const EditServices&) -> Plan { return replace(a.text("markerId"), TimelineMarker { a.text("name"), a.ticks("positionTicks") }); } },
        { "marker.remove", "Remove a timeline marker", { { "markerId", "string" } },
            [](const Project&, const Arguments& a, const EditServices&) -> Plan { return Apply { { Erase<TimelineMarker> { a.text("markerId") } } }; } },
        { "routing.send_remove", "Remove a send route", { { "routeId", "string" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan { return planRoutingEdit(p, RemoveSend { a.text("routeId") }); } },
        { "routing.set", "Create or replace a send or output route",
            { { "routeId", "string" }, { "sourceTrackId", "string" }, { "destinationTrackId", "string" },
                { "kind", "string" }, { "gainDb", "number", "dB" }, { "preFader", "boolean" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan {
                const auto id = a.text("routeId");
                const auto destination = a.text("destinationTrackId");
                const auto kind = a.text("kind");
                if (kind != "send" && kind != "output") throw std::invalid_argument("Route kind must be send or output");
                Route route { a.text("sourceTrackId"), destination.empty() ? std::nullopt : std::optional(destination),
                    kind == "output" ? RouteKind::output : RouteKind::send, a.number("gainDb"), a.boolean("preFader") };
                return planRoutingEdit(p, SetRoute { id, std::move(route), p.routes.contains(id) ? PutMode::replace : PutMode::create });
            } },
        { "automation.lane_create", "Create a track or plug-in automation lane",
            { { "target", "string" }, { "targetId", "string" }, { "parameterId", "string" } },
            [](const Project& p, const Arguments& a, const EditServices& services) -> Plan {
                return planAutomationEdit(p, CreateAutomationLane { services.newId(),
                    { automationTarget(a.text("target")), a.text("targetId"), a.text("parameterId") } });
            } },
        { "automation.point_set", "Add or replace an automation point",
            { { "laneId", "string" }, { "pointId", "string" }, { "positionTicks", "string", "ticks" }, { "value", "number" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan {
                const auto lane = a.text("laneId");
                const auto point = a.text("pointId");
                const auto found = p.automation.find(lane);
                const auto mode = found != p.automation.end() && found->second.points.contains(point) ? PutMode::replace : PutMode::create;
                return planAutomationEdit(p, PutAutomationPoint { lane, point, { a.ticks("positionTicks"), a.number("value") }, mode });
            } },
        { "automation.range_replace", "Replace points in an automation range",
            { { "laneId", "string" }, { "beginTicks", "string", "ticks" }, { "endTicks", "string", "ticks" }, { "points", "object" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan {
                return planAutomationEdit(p, ReplaceAutomationRange { a.text("laneId"), a.ticks("beginTicks"),
                    a.ticks("endTicks"), automationPoints(a.json.at("points")) });
            } },
        { "midi.control_set", "Add or replace a MIDI control (-1 for pitch bend)",
            { { "clipId", "string" }, { "eventId", "string" }, { "positionTicks", "string", "ticks" },
                { "controller", "integer" }, { "value", "integer" }, { "order", "integer" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan {
                const auto clip = a.text("clipId");
                const auto event = a.text("eventId");
                const auto found = p.midiClips.find(clip);
                const auto existing = found != p.midiClips.end() && p.patterns.at(found->second.patternId).controls.contains(event);
                return planMidiEdit(p, SetMidiControl { clip, event,
                    { a.ticks("positionTicks"), a.integer("controller"), a.integer("value"), a.integer("order") },
                    existing ? PutMode::replace : PutMode::create });
            } },
        { "takes.create", "Group clips into takes", { { "primaryId", "string" }, { "clipIds", "array" } },
            [](const Project& p, const Arguments& a, const EditServices& services) -> Plan {
                const auto clips = a.ids("clipIds");
                return planTakeEdit(p, CreateTakeGroup { services.newId(), a.text("primaryId"), { clips.begin(), clips.end() } });
            } },
        { "plugin.set_bypass", "Set plug-in bypass", { { "pluginId", "string" }, { "bypassed", "boolean" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan {
                const auto id = a.text("pluginId");
                const auto found = p.plugins.find(id);
                if (found == p.plugins.end()) throw std::invalid_argument("Unknown plug-in ID");

                auto plugin = found->second;
                plugin.bypassed = a.boolean("bypassed");
                return replace(id, std::move(plugin));
            } },
        { "automation.lane_remove", "Remove an automation lane", { { "laneId", "string" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan { return planAutomationEdit(p, EraseAutomationLane { a.text("laneId") }); } },
        { "automation.points_remove", "Remove automation points", { { "laneId", "string" }, { "pointIds", "array" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan { return planAutomationEdit(p, EraseAutomationPoints { a.text("laneId"), a.ids("pointIds") }); } },
        { "plugin.add", "Insert a registered instrument or effect",
            { { "trackId", "string" }, { "identity", "string" } },
            [](const Project& p, const Arguments& a, const EditServices& services) -> Plan {
                const auto trackId = a.text("trackId");
                auto track = trackFor(p, trackId);
                Plugin plugin;
                plugin.identifier = a.text("identity");
                const auto instrument = instrumentRole(services, plugin.identifier);
                const auto id = services.newId();
                if (instrument) {
                    const bool hasInstrument = std::ranges::any_of(track.pluginChain, [&](const auto& entry) {
                        return instrumentRole(services, p.plugins.at(entry).identifier);
                    });
                    if (track.kind != TrackKind::midi || hasInstrument)
                        throw std::invalid_argument("Adding an instrument requires a MIDI track without an instrument");

                    track.pluginChain.insert(track.pluginChain.begin(), id);
                } else {
                    track.pluginChain.push_back(id);
                }

                return Apply { { Put<Plugin> { id, std::move(plugin) },
                    Put<Track> { trackId, std::move(track), PutMode::replace } } };
            } },
        { "plugin.replace", "Replace a plug-in with a registered plug-in of the same role",
            { { "trackId", "string" }, { "pluginId", "string" }, { "identity", "string" } },
            [](const Project& p, const Arguments& a, const EditServices& services) -> Plan {
                const auto id = a.text("pluginId");
                const auto found = p.plugins.find(id);
                if (found == p.plugins.end()) throw std::invalid_argument("Unknown plug-in ID");
                Plugin replacement;
                replacement.identifier = a.text("identity");
                if (replacement.identifier == found->second.identifier
                    || instrumentRole(services, replacement.identifier) != instrumentRole(services, found->second.identifier))
                    throw std::invalid_argument("Choose a different plug-in of the same role");

                return planPluginChainEdit(p, a.text("trackId"), id, ReplacePluginInChain { services.newId(), std::move(replacement) });
            } },
        { "plugin.set_parameter", "Set a live plug-in parameter to a normalized value",
            { { "pluginId", "string" }, { "parameterId", "string" }, { "value", "number", "normalized 0 to 1" } },
            [](const Project& p, const Arguments& a, const EditServices& services) -> Plan {
                const auto id = a.text("pluginId");
                const auto parameter = a.text("parameterId");
                const auto value = a.number("value");
                if (value < 0 || value > 1 || !p.plugins.contains(id) || !services.hasParameter(id, parameter))
                    throw std::invalid_argument("Choose an active parameter and a value from 0 to 1");

                auto plugin = p.plugins.at(id);
                const auto normalized = static_cast<double>(static_cast<float>(value));
                if (plugin.stateHash) plugin.parameterOverrides[parameter] = normalized;
                plugin.parameters[parameter] = normalized;
                return replace(id, std::move(plugin));
            } },
        { "plugin.remove", "Remove a plug-in from its track", { { "trackId", "string" }, { "pluginId", "string" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan { return planPluginChainEdit(p, a.text("trackId"), a.text("pluginId"), RemovePluginFromChain {}); } },
        { "plugin.move_earlier", "Move a plug-in one slot earlier", { { "trackId", "string" }, { "pluginId", "string" } },
            [](const Project& p, const Arguments& a, const EditServices& services) -> Plan { return planPluginMove(p, a, services, PluginChainDirection::earlier); } },
        { "plugin.move_later", "Move a plug-in one slot later", { { "trackId", "string" }, { "pluginId", "string" } },
            [](const Project& p, const Arguments& a, const EditServices& services) -> Plan { return planPluginMove(p, a, services, PluginChainDirection::later); } },
        { "takes.use", "Select a whole take", { { "groupId", "string" }, { "takeId", "string" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan { return planTakeEdit(p, UseWholeTake { a.text("groupId"), a.text("takeId") }); } },
        { "takes.comp", "Use a take for the specified tick range", { { "groupId", "string" }, { "takeId", "string" }, { "beginTicks", "string", "ticks" }, { "endTicks", "string", "ticks" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan { return planTakeEdit(p, ReplaceCompRange { a.text("groupId"), { a.text("takeId"), a.ticks("beginTicks"), a.ticks("endTicks") } }); } },
        { "takes.dissolve", "Dissolve a take group", { { "groupId", "string" } },
            [](const Project& p, const Arguments& a, const EditServices&) -> Plan { return planTakeEdit(p, DissolveTakeGroup { a.text("groupId") }); } },
    };
    return commands;
}

void validateArguments(const CommandDefinition& definition, const Json& args)
{
    if (!args.is_object() || args.size() != definition.parameters.size())
        throw std::invalid_argument("Invalid argument fields for " + std::string(definition.name));

    for (const auto& parameter : definition.parameters) {
        const auto& value = args.at(parameter.name);
        const std::string_view type = parameter.type;
        const bool valid = type == "string" ? value.is_string()
            : type == "boolean" ? value.is_boolean()
            : type == "array" ? value.is_array()
            : type == "object" ? value.is_object()
            : type == "integer" ? value.is_number_integer() : value.is_number();
        if (!valid) throw std::invalid_argument(std::string(parameter.name) + " requires type " + parameter.type);
    }
}

}

std::uint64_t decimalUnsigned(const nlohmann::json& value) { return decimal<std::uint64_t>(value); }

nlohmann::json issuesJson(const project::ValidationIssues& issues)
{
    auto result = Json::array();
    for (const auto& issue : issues)
        result.push_back({ { "path", issue.path }, { "code", issue.code }, { "message", issue.message } });
    return result;
}

nlohmann::json editCommands()
{
    auto result = Json::array();
    for (const auto& command : definitions()) {
        auto properties = Json::object();
        auto required = Json::array();
        for (const auto& parameter : command.parameters) {
            auto field = Json { { "type", parameter.type } };
            if (std::string_view(parameter.type) == "array") field["items"] = { { "type", "string" } };
            if (*parameter.unit) field["description"] = parameter.unit;
            properties[parameter.name] = std::move(field);
            required.push_back(parameter.name);
        }

        result.push_back({ { "name", command.name }, { "description", command.description },
            { "effect", "edit" }, { "undo", "transaction" }, { "externalEffects", false },
            { "conditions", Json::array({ "active_project", "editing_available" }) },
            { "inputSchema", { { "type", "object" }, { "properties", std::move(properties) },
                { "required", std::move(required) }, { "additionalProperties", false } } } });
    }

    return result;
}

std::variant<project::Apply, project::ValidationIssues> planEdits(
    const project::ProjectSnapshot& source, const nlohmann::json& commands, const EditServices& services)
{
    if (!commands.is_array() || commands.empty() || commands.size() > 64)
        return ValidationIssues { { "commands", "invalid_batch", "An edit requires 1 to 64 intents" } };

    Apply batch;
    // Each planner sees the candidate produced by previous intents, without touching the live Editor.
    Editor candidate(*source.project, source.generation, 1, commands.size());
    for (std::size_t i = 0; i < commands.size(); ++i) {
        const auto path = "commands/" + std::to_string(i);
        try {
            const auto& intent = commands[i];
            if (!intent.is_object() || intent.size() != 2)
                throw std::invalid_argument("Expected name and args");
            const auto name = intent.at("name").get<std::string>();
            const auto definition = std::ranges::find_if(definitions(), [&](const auto& command) { return command.name == name; });
            if (definition == definitions().end()) return ValidationIssues { { path, "unknown_command", name } };

            const auto& args = intent.at("args");
            validateArguments(*definition, args);
            const auto current = candidate.snapshot();
            auto planned = definition->plan(*current.project, { args }, services);
            if (auto* issues = std::get_if<ValidationIssues>(&planned)) {
                for (auto& issue : *issues) issue.path = path + "/" + issue.path;
                return std::move(*issues);
            }

            auto apply = std::get<Apply>(std::move(planned));
            if (commands.size() > 1) {
                const auto checked = candidate.execute({ std::to_string(i), current.generation, current.revision, apply });
                if (!checked.accepted) return checked.errors;
            }
            batch.commands.insert(batch.commands.end(), std::make_move_iterator(apply.commands.begin()),
                std::make_move_iterator(apply.commands.end()));
        } catch (const Json::exception& error) {
            return ValidationIssues { { path, "invalid_arguments", error.what() } };
        } catch (const std::invalid_argument& error) {
            return ValidationIssues { { path, "invalid_arguments", error.what() } };
        }
    }

    return batch;
}

}
