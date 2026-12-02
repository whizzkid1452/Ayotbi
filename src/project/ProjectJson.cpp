#include "ProjectJson.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <optional>
#include <set>
#include <stdexcept>

namespace ayotbi::project {
using Json = nlohmann::json;
namespace {

// The DOM callback parser scans its parent for discarded children after each
// nested object. A separate SAX syntax pass keeps duplicate/depth validation
// without that quadratic scan for large note and automation maps.
class ProjectJsonSyntax final : public nlohmann::json_sax<Json> {
public:
    bool null() override { return valueDepth(); }
    bool boolean(bool) override { return valueDepth(); }
    bool number_integer(Json::number_integer_t) override { return valueDepth(); }
    bool number_unsigned(Json::number_unsigned_t) override { return valueDepth(); }
    bool number_float(Json::number_float_t, const Json::string_t&) override { return valueDepth(); }
    bool string(Json::string_t&) override { return valueDepth(); }
    bool binary(Json::binary_t&) override { return valueDepth(); }
    bool start_object(std::size_t) override
    {
        if (!valueDepth()) return false;
        containers_.emplace_back(std::set<std::string> {}); return true;
    }
    bool key(Json::string_t& key) override
    {
        if (!valueDepth()) return false;
        if (containers_.empty() || !containers_.back()) return fail("Invalid JSON object key");
        if (!containers_.back()->insert(key).second) return fail("Duplicate JSON key: " + key);
        return true;
    }
    bool end_object() override { containers_.pop_back(); return true; }
    bool start_array(std::size_t) override
    {
        if (!valueDepth()) return false;
        containers_.emplace_back(std::nullopt); return true;
    }
    bool end_array() override { containers_.pop_back(); return true; }
    bool parse_error(std::size_t, const std::string&, const nlohmann::detail::exception& exception) override { return fail(exception.what()); }
    [[nodiscard]] const std::string& error() const { return error_; }

private:
    bool valueDepth() { return containers_.size() <= 64 || fail("JSON nesting exceeds the project format limit"); }
    bool fail(std::string message) { error_ = std::move(message); return false; }
    std::vector<std::optional<std::set<std::string>>> containers_;
    std::string error_;
};

void fields(const Json& object, std::initializer_list<const char*> names, std::initializer_list<const char*> optional = {})
{
    if (!object.is_object()) throw std::invalid_argument("Expected object");

    const auto optionalCount = std::count_if(optional.begin(), optional.end(), [&object](const auto* name) {
        return object.contains(name);
    });
    if (object.size() != names.size() + static_cast<std::size_t>(optionalCount))
        throw std::invalid_argument("Object contains missing or unknown fields");
    for (const auto* name : names)
        if (!object.contains(name)) throw std::invalid_argument(std::string("Missing field: ") + name);
}

std::int64_t integer(const Json& object, const char* name)
{
    const auto& value = object.at(name);
    if (!value.is_number_integer())
        throw std::invalid_argument(std::string("Expected integer: ") + name);
    if (value.is_number_unsigned() && value.get<std::uint64_t>() > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
        throw std::invalid_argument(std::string("Integer exceeds int64: ") + name);
    return value.get<std::int64_t>();
}

int smallInteger(const Json& object, const char* name)
{
    const auto value = integer(object, name);
    if (value < std::numeric_limits<int>::min() || value > std::numeric_limits<int>::max())
        throw std::invalid_argument(std::string("Integer exceeds int32: ") + name);
    return static_cast<int>(value);
}

double number(const Json& object, const std::string& name)
{
    const auto& value = object.at(name);
    if (!value.is_number() || !std::isfinite(value.get<double>()))
        throw std::invalid_argument(std::string("Expected finite number: ") + name);
    return value.get<double>();
}

std::string text(const Json& object, const char* name)
{
    return object.at(name).get<std::string>();
}

std::optional<std::string> optionalText(const Json& object, const char* name)
{
    if (object.at(name).is_null()) return std::nullopt;
    return text(object, name);
}

template <typename T>
T enumValue(const Json& object, const char* name, std::initializer_list<std::pair<const char*, T>> values)
{
    const auto value = text(object, name);
    for (const auto& [label, result] : values) if (value == label) return result;
    throw std::invalid_argument(std::string("Unknown enum value: ") + name + "=" + value);
}

template <typename T>
std::map<std::string, T> objectMap(const Json& object, const char* name)
{
    const auto& value = object.at(name);
    if (!value.is_object()) throw std::invalid_argument(std::string("Expected object map: ") + name);
    return value.get<std::map<std::string, T>>();
}

void normaliseNumbers(Json& value)
{
    if (value.is_number_float() && value.get<double>() == 0.0) value = 0.0;
    else if (value.is_structured()) for (auto& child : value) normaliseNumbers(child);
}

}

void to_json(Json& j, const Track& v)
{
    j = { { "name", v.name }, { "kind", v.kind == TrackKind::audio ? "audio" : v.kind == TrackKind::midi ? "midi" : "bus" },
          { "gainDb", v.gainDb }, { "pan", v.pan }, { "muted", v.muted }, { "solo", v.solo }, { "pluginChain", v.pluginChain } };
    if (!v.enabled) j["enabled"] = false;
    if (v.colour) j["colour"] = *v.colour;
    if (v.folderId) j["folderId"] = *v.folderId;
    for (const auto& [note, pad] : v.drumPads)
        j["drumPads"][std::to_string(note)] = { { "assetHash", pad.assetHash }, { "name", pad.name } };

    if (v.frozen) j["frozen"] = { { "assetHash", v.frozen->assetHash }, { "positionTicks", v.frozen->position.value } };
}

void from_json(const Json& j, Track& v)
{
    fields(j, { "name", "kind", "gainDb", "pan", "muted", "solo", "pluginChain" }, { "enabled", "colour", "folderId", "frozen", "drumPads" });
    v.name = text(j, "name");
    v.kind = enumValue<TrackKind>(j, "kind", { { "audio", TrackKind::audio }, { "midi", TrackKind::midi }, { "bus", TrackKind::bus } });
    v.gainDb = number(j, "gainDb"); v.pan = number(j, "pan");
    v.muted = j.at("muted").get<bool>(); v.solo = j.at("solo").get<bool>();
    v.pluginChain = j.at("pluginChain").get<std::vector<Id>>();
    v.enabled = j.value("enabled", true);
    if (j.contains("colour")) v.colour = smallInteger(j, "colour");
    if (j.contains("folderId")) v.folderId = text(j, "folderId");
    if (j.contains("drumPads")) {
        const auto& pads = j.at("drumPads");
        if (!pads.is_object()) throw std::invalid_argument("Expected a drum pad map");

        for (const auto& [key, pad] : pads.items()) {
            int note = 0;
            const auto parsed = std::from_chars(key.data(), key.data() + key.size(), note);
            if (parsed.ec != std::errc {} || std::to_string(note) != key)
                throw std::invalid_argument("Invalid drum pad note");

            fields(pad, { "assetHash", "name" });
            v.drumPads.emplace(note, PadSample { text(pad, "assetHash"), text(pad, "name") });
        }
    }
    if (j.contains("frozen")) {
        const auto& frozen = j.at("frozen");
        fields(frozen, { "assetHash", "positionTicks" });
        v.frozen = FrozenTrackAudio { text(frozen, "assetHash"), { integer(frozen, "positionTicks") } };
    }
}

void to_json(Json& j, const TrackFolder& folder)
{
    j = { { "name", folder.name }, { "collapsed", folder.collapsed }, { "linkedEditing", folder.linkedEditing } };
    if (folder.parentId) j["parentId"] = *folder.parentId;
}

void from_json(const Json& j, TrackFolder& folder)
{
    fields(j, { "name", "collapsed", "linkedEditing" }, { "parentId" });
    folder.name = text(j, "name");
    folder.collapsed = j.at("collapsed").get<bool>();
    folder.linkedEditing = j.at("linkedEditing").get<bool>();
    if (j.contains("parentId")) folder.parentId = text(j, "parentId");
}

void to_json(Json& j, const AudioAsset& v)
{
    j = { { "sampleRateHz", v.sampleRateHz }, { "channels", v.channels }, { "lengthSamples", v.length.value } };
}

void from_json(const Json& j, AudioAsset& v)
{
    fields(j, { "sampleRateHz", "channels", "lengthSamples" });
    v.sampleRateHz = smallInteger(j, "sampleRateHz"); v.channels = smallInteger(j, "channels");
    v.length = { integer(j, "lengthSamples") };
}

void to_json(Json& j, const AudioClip& v)
{
    j = { { "trackId", v.trackId }, { "assetHash", v.assetHash }, { "positionTicks", v.position.value },
          { "sourceOffsetSamples", v.sourceOffset.value }, { "sourceLengthSamples", v.sourceLength.value },
          { "fadeInSamples", v.fadeIn.value }, { "fadeOutSamples", v.fadeOut.value }, { "gainDb", v.gainDb } };
    for (const auto& anchor : v.warp)
        j["warp"].push_back({ { "sourceSample", anchor.source.value }, { "beatTicks", anchor.beat.value } });
    if (v.sourceBpm) j["sourceBpm"] = *v.sourceBpm;
    if (v.transposeSemitones != 0) j["transposeSemitones"] = v.transposeSemitones;
    if (v.loop) j["loop"] = { { "phaseSamples", v.loop->phase.value }, { "lengthSamples", v.loop->length.value } };
}

void from_json(const Json& j, AudioClip& v)
{
    fields(j, { "trackId", "assetHash", "positionTicks", "sourceOffsetSamples", "sourceLengthSamples", "fadeInSamples", "fadeOutSamples", "gainDb" },
        { "sourceBpm", "transposeSemitones", "loop", "warp" });
    v.trackId = text(j, "trackId"); v.assetHash = text(j, "assetHash");
    v.position = { integer(j, "positionTicks") }; v.sourceOffset = { integer(j, "sourceOffsetSamples") };
    v.sourceLength = { integer(j, "sourceLengthSamples") }; v.fadeIn = { integer(j, "fadeInSamples") };
    v.fadeOut = { integer(j, "fadeOutSamples") }; v.gainDb = number(j, "gainDb");
    v.warp.clear();
    if (j.contains("warp")) {
        const auto& anchors = j.at("warp");
        if (!anchors.is_array()) throw std::invalid_argument("Expected a warp marker list");

        for (const auto& anchor : anchors) {
            fields(anchor, { "sourceSample", "beatTicks" });
            v.warp.push_back({ { integer(anchor, "sourceSample") }, { integer(anchor, "beatTicks") } });
        }
    }
    v.sourceBpm = j.contains("sourceBpm") ? std::optional(number(j, "sourceBpm")) : std::nullopt;
    v.transposeSemitones = j.contains("transposeSemitones") ? smallInteger(j, "transposeSemitones") : 0;
    v.loop.reset();
    if (j.contains("loop")) {
        const auto& loop = j.at("loop");
        fields(loop, { "phaseSamples", "lengthSamples" });
        v.loop = ClipLoop<Samples> { { integer(loop, "phaseSamples") }, { integer(loop, "lengthSamples") } };
    }
}

void to_json(Json& j, const Note& v)
{
    j = { { "positionTicks", v.position.value }, { "lengthTicks", v.length.value }, { "pitch", v.pitch }, { "velocity", v.velocity } };
}

void from_json(const Json& j, Note& v)
{
    fields(j, { "positionTicks", "lengthTicks", "pitch", "velocity" });
    v.position = { integer(j, "positionTicks") }; v.length = { integer(j, "lengthTicks") };
    v.pitch = smallInteger(j, "pitch"); v.velocity = smallInteger(j, "velocity");
}

void to_json(Json& j, const MidiControl& v)
{
    j = { { "positionTicks", v.position.value }, { "controller", v.controller },
        { "value", v.value }, { "order", v.order } };
}

void from_json(const Json& j, MidiControl& v)
{
    fields(j, { "positionTicks", "controller", "value", "order" });
    v = { { integer(j, "positionTicks") }, smallInteger(j, "controller"),
        smallInteger(j, "value"), smallInteger(j, "order") };
}

void to_json(Json& j, const Pattern& v)
{
    j = { { "lengthTicks", v.length.value }, { "notes", v.notes } };
    if (!v.controls.empty()) j["controls"] = v.controls;
}

void from_json(const Json& j, Pattern& v)
{
    fields(j, { "lengthTicks", "notes" }, { "controls" });
    v.length = { integer(j, "lengthTicks") };
    v.notes = objectMap<Note>(j, "notes");
    v.controls = j.contains("controls") ? objectMap<MidiControl>(j, "controls") : std::map<Id, MidiControl> {};
}

void to_json(Json& j, const MidiClip& v)
{
    j = { { "trackId", v.trackId }, { "patternId", v.patternId }, { "positionTicks", v.position.value },
          { "sourceOffsetTicks", v.sourceOffset.value }, { "lengthTicks", v.length.value } };
    if (v.loop) j["loop"] = { { "phaseTicks", v.loop->phase.value }, { "lengthTicks", v.loop->length.value } };
}

void from_json(const Json& j, MidiClip& v)
{
    fields(j, { "trackId", "patternId", "positionTicks", "sourceOffsetTicks", "lengthTicks" }, { "loop" });
    v.trackId = text(j, "trackId"); v.patternId = text(j, "patternId");
    v.position = { integer(j, "positionTicks") }; v.sourceOffset = { integer(j, "sourceOffsetTicks") };
    v.length = { integer(j, "lengthTicks") };
    v.loop.reset();
    if (j.contains("loop")) {
        const auto& loop = j.at("loop");
        fields(loop, { "phaseTicks", "lengthTicks" });
        v.loop = ClipLoop<Ticks> { { integer(loop, "phaseTicks") }, { integer(loop, "lengthTicks") } };
    }
}

void to_json(Json& j, const Plugin& v)
{
    j = { { "format", v.format == PluginFormat::vst3 ? "vst3" : "au" }, { "identifier", v.identifier },
          { "stateHash", v.stateHash ? Json(*v.stateHash) : Json(nullptr) }, { "parameters", v.parameters } };
    if (v.bypassed) j["bypassed"] = true;
    if (!v.parameterOverrides.empty()) j["parameterOverrides"] = v.parameterOverrides;
    if (v.sidechainSource) j["sidechainSource"] = *v.sidechainSource;
}

void from_json(const Json& j, Plugin& v)
{
    fields(j, { "format", "identifier", "stateHash", "parameters" }, { "bypassed", "parameterOverrides", "sidechainSource" });
    v.bypassed = j.contains("bypassed") && j.at("bypassed").get<bool>();
    v.format = enumValue<PluginFormat>(j, "format", { { "vst3", PluginFormat::vst3 }, { "au", PluginFormat::audioUnit } });
    v.identifier = text(j, "identifier"); v.stateHash = optionalText(j, "stateHash");
    if (j.contains("sidechainSource")) v.sidechainSource = text(j, "sidechainSource");
    const auto readParameters = [](const Json& object, auto& parameters) {
        if (!object.is_object()) throw std::invalid_argument("Expected parameter object");

        for (const auto& [key, value] : object.items()) {
            (void)value;
            parameters.emplace(key, number(object, key));
        }
    };
    readParameters(j.at("parameters"), v.parameters);
    if (j.contains("parameterOverrides")) readParameters(j.at("parameterOverrides"), v.parameterOverrides);
}

void to_json(Json& j, const Route& v)
{
    auto kind = "output";
    if (v.kind == RouteKind::send) kind = "send";
    if (v.kind == RouteKind::instrumentOutput) kind = "instrumentOutput";

    j = { { "sourceTrackId", v.sourceTrackId }, { "destinationTrackId", v.destinationTrackId ? Json(*v.destinationTrackId) : Json(nullptr) },
          { "kind", kind }, { "gainDb", v.gainDb }, { "preFader", v.preFader } };
    if (v.instrumentOutput)
        j["instrumentOutput"] = { { "pluginId", v.instrumentOutput->pluginId }, { "busIndex", v.instrumentOutput->busIndex } };
}

void from_json(const Json& j, Route& v)
{
    fields(j, { "sourceTrackId", "destinationTrackId", "kind", "gainDb", "preFader" }, { "instrumentOutput" });
    v.sourceTrackId = text(j, "sourceTrackId"); v.destinationTrackId = optionalText(j, "destinationTrackId");
    v.kind = enumValue<RouteKind>(j, "kind",
        { { "output", RouteKind::output }, { "send", RouteKind::send }, { "instrumentOutput", RouteKind::instrumentOutput } });
    if (j.contains("instrumentOutput")) {
        const auto& output = j.at("instrumentOutput");
        fields(output, { "pluginId", "busIndex" });
        v.instrumentOutput = InstrumentOutput { text(output, "pluginId"), smallInteger(output, "busIndex") };
    }
    v.gainDb = number(j, "gainDb"); v.preFader = j.at("preFader").get<bool>();
}

void to_json(Json& j, const AutomationPoint& v)
{
    j = { { "positionTicks", v.position.value }, { "value", v.value } };
}

void from_json(const Json& j, AutomationPoint& v)
{
    fields(j, { "positionTicks", "value" });
    v.position = { integer(j, "positionTicks") }; v.value = number(j, "value");
}

void to_json(Json& j, const AutomationLane& v)
{
    const auto* target = v.target == AutomationTarget::trackGain ? "trackGain" : v.target == AutomationTarget::trackPan ? "trackPan" : "pluginParameter";
    j = { { "target", target }, { "targetId", v.targetId }, { "parameterId", v.parameterId }, { "points", v.points } };
}

void from_json(const Json& j, AutomationLane& v)
{
    fields(j, { "target", "targetId", "parameterId", "points" });
    v.target = enumValue<AutomationTarget>(j, "target", { { "trackGain", AutomationTarget::trackGain },
        { "trackPan", AutomationTarget::trackPan }, { "pluginParameter", AutomationTarget::pluginParameter } });
    v.targetId = text(j, "targetId"); v.parameterId = text(j, "parameterId");
    v.points = objectMap<AutomationPoint>(j, "points");
}

void to_json(Json& j, const TempoPoint& v)
{
    j = { { "id", v.id }, { "positionTicks", v.position.value }, { "bpm", v.bpm } };
}

void from_json(const Json& j, TempoPoint& v)
{
    fields(j, { "id", "positionTicks", "bpm" });
    v.id = text(j, "id"); v.position = { integer(j, "positionTicks") }; v.bpm = number(j, "bpm");
}

void to_json(Json& j, const TimeSignature& v)
{
    j = { { "id", v.id }, { "positionTicks", v.position.value }, { "numerator", v.numerator }, { "denominator", v.denominator } };
}

void from_json(const Json& j, TimeSignature& v)
{
    fields(j, { "id", "positionTicks", "numerator", "denominator" });
    v.id = text(j, "id"); v.position = { integer(j, "positionTicks") };
    v.numerator = smallInteger(j, "numerator"); v.denominator = smallInteger(j, "denominator");
}

void to_json(Json& j, const TimelineMarker& v)
{
    j = { { "name", v.name }, { "positionTicks", v.position.value } };
}

void from_json(const Json& j, TimelineMarker& v)
{
    fields(j, { "name", "positionTicks" });
    v = { text(j, "name"), { integer(j, "positionTicks") } };
}

void to_json(Json& j, const TakeSection& v)
{
    j = { { "takeId", v.takeId }, { "beginTicks", v.begin.value }, { "endTicks", v.end.value }, { "wholeTake", v.wholeTake } };
}

void from_json(const Json& j, TakeSection& v)
{
    fields(j, { "takeId", "beginTicks", "endTicks", "wholeTake" });
    v = { text(j, "takeId"), { integer(j, "beginTicks") }, { integer(j, "endTicks") }, j.at("wholeTake").get<bool>() };
}

void to_json(Json& j, const TakeGroup& v)
{
    j = { { "trackId", v.trackId }, { "audioTakes", v.audioTakes }, { "midiTakes", v.midiTakes }, { "sections", v.sections } };
    if (v.captureGroup) j["captureGroup"] = *v.captureGroup;
    if (!v.takeOrder.empty()) j["takeOrder"] = v.takeOrder;
}

void from_json(const Json& j, TakeGroup& v)
{
    fields(j, { "trackId", "audioTakes", "midiTakes", "sections" }, { "captureGroup", "takeOrder" });
    v = { text(j, "trackId"), objectMap<AudioClip>(j, "audioTakes"),
        objectMap<MidiClip>(j, "midiTakes"), j.at("sections").get<std::vector<TakeSection>>() };
    if (j.contains("captureGroup")) v.captureGroup = text(j, "captureGroup");
    if (j.contains("takeOrder")) v.takeOrder = j.at("takeOrder").get<std::vector<Id>>();
}

namespace {

constexpr std::initializer_list<std::pair<const char*, Scale>> musicalScales {
    { "major", Scale::major },
    { "naturalMinor", Scale::naturalMinor },
    { "harmonicMinor", Scale::harmonicMinor },
    { "dorian", Scale::dorian },
    { "mixolydian", Scale::mixolydian },
    { "majorPentatonic", Scale::majorPentatonic },
    { "minorPentatonic", Scale::minorPentatonic }
};

}

void to_json(Json& j, const Project& v)
{
    j = { { "schemaVersion", v.schemaVersion }, { "id", v.id }, { "name", v.name },
          { "ticksPerQuarter", v.ticksPerQuarter }, { "sampleRateHz", v.sampleRateHz }, { "masterGainDb", v.masterGainDb },
          { "tempoMap", v.tempoMap }, { "timeSignatures", v.timeSignatures }, { "trackOrder", v.trackOrder },
          { "tracks", v.tracks }, { "assets", v.assets }, { "audioClips", v.audioClips }, { "patterns", v.patterns },
          { "midiClips", v.midiClips }, { "plugins", v.plugins }, { "routes", v.routes }, { "automation", v.automation } };
    if (!v.markers.empty()) j["markers"] = v.markers;
    if (!v.takeGroups.empty()) j["takeGroups"] = v.takeGroups;
    if (!v.trackFolders.empty()) j["trackFolders"] = v.trackFolders;
    if (v.barOne.value != 0) j["barOneTick"] = v.barOne.value;
    if (v.musicalKey) {
        const auto scale = std::find_if(musicalScales.begin(), musicalScales.end(),
            [&](const auto& entry) { return entry.second == v.musicalKey->scale; });
        if (scale == musicalScales.end()) throw std::invalid_argument("Unknown musical scale");

        j["musicalKey"] = { { "root", v.musicalKey->root }, { "scale", scale->first } };
    }
}

void from_json(const Json& j, Project& v)
{
    fields(j, { "schemaVersion", "id", "name", "ticksPerQuarter", "sampleRateHz", "masterGainDb", "tempoMap", "timeSignatures",
                "trackOrder", "tracks", "assets", "audioClips", "patterns", "midiClips", "plugins", "routes", "automation" },
        { "markers", "takeGroups", "musicalKey", "trackFolders", "barOneTick" });
    v.schemaVersion = smallInteger(j, "schemaVersion"); v.id = text(j, "id"); v.name = text(j, "name");
    v.ticksPerQuarter = smallInteger(j, "ticksPerQuarter"); v.sampleRateHz = smallInteger(j, "sampleRateHz");
    v.masterGainDb = number(j, "masterGainDb"); v.tempoMap = j.at("tempoMap").get<std::vector<TempoPoint>>();
    v.timeSignatures = j.at("timeSignatures").get<std::vector<TimeSignature>>();
    v.trackOrder = j.at("trackOrder").get<std::vector<Id>>(); v.tracks = objectMap<Track>(j, "tracks");
    v.assets = objectMap<AudioAsset>(j, "assets"); v.audioClips = objectMap<AudioClip>(j, "audioClips");
    v.patterns = objectMap<Pattern>(j, "patterns"); v.midiClips = objectMap<MidiClip>(j, "midiClips");
    v.plugins = objectMap<Plugin>(j, "plugins"); v.routes = objectMap<Route>(j, "routes");
    v.automation = objectMap<AutomationLane>(j, "automation");
    v.markers = j.contains("markers") ? objectMap<TimelineMarker>(j, "markers") : std::map<Id, TimelineMarker> {};
    v.takeGroups = j.contains("takeGroups") ? objectMap<TakeGroup>(j, "takeGroups") : std::map<Id, TakeGroup> {};
    v.trackFolders = j.contains("trackFolders") ? objectMap<TrackFolder>(j, "trackFolders") : std::map<Id, TrackFolder> {};
    v.barOne = { j.contains("barOneTick") ? integer(j, "barOneTick") : 0 };
    v.musicalKey.reset();
    if (j.contains("musicalKey")) {
        const auto& key = j.at("musicalKey");
        fields(key, { "root", "scale" });
        v.musicalKey = MusicalKey { smallInteger(key, "root"), enumValue(key, "scale", musicalScales) };
    }
}

Json detail::parseCheckedJson(std::string_view input)
{
    ProjectJsonSyntax syntax;
    if (!Json::sax_parse(input.begin(), input.end(), &syntax)) throw std::invalid_argument(syntax.error());
    return Json::parse(input.begin(), input.end());
}

ProjectReadResult readProjectJson(std::string_view input)
{
    try {
        const auto root = detail::parseCheckedJson(input);
        const auto version = smallInteger(root, "schemaVersion");
        if (version < 1 || version > latestProjectSchema)
            return ValidationIssues { { "schemaVersion", "unsupported_schema", "Project schema version is unsupported" } };
        auto project = root.get<Project>();
        auto issues = validateProject(project);
        if (!issues.empty()) return issues;
        return project;
    } catch (const Json::exception& error) {
        return ValidationIssues { { "json", "invalid_json", error.what() } };
    } catch (const std::invalid_argument& error) {
        return ValidationIssues { { "json", "invalid_json", error.what() } };
    }
}

ProjectWriteResult writeProjectJson(const Project& project)
{
    auto issues = validateProject(project);
    if (!issues.empty()) return issues;
    try {
        Json root = project;
        normaliseNumbers(root);
        return root.dump(2) + "\n";
    } catch (const Json::exception& error) {
        return ValidationIssues { { "json", "invalid_json", error.what() } };
    }
}

}
