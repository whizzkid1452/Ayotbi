#include "MusicDiff.h"
#include "TrackFolderEdit.h"

#include <nlohmann/json.hpp>
#include <set>

namespace ayotbi::project {
namespace {
using Json = nlohmann::json;
using Kind = MusicObjectKind;

std::string escape(const std::string& key)
{
    std::string encoded;
    for (const char c : key) {
        if (c == '~') encoded += "~0";
        else if (c == '/') encoded += "~1";
        else encoded += c;
    }
    return encoded;
}

const Json* child(const Json* object, const std::string& key)
{
    if (!object) return nullptr;
    const auto found = object->find(key);
    return found == object->end() ? nullptr : &*found;
}

std::set<std::string> keys(const Json* before, const Json* after)
{
    std::set<std::string> result;
    for (const auto* object : { before, after })
        if (object)
            for (const auto& entry : object->items()) result.insert(entry.key());
    return result;
}

bool equal(const Json* before, const Json* after)
{
    return before && after ? *before == *after : before == after;
}

Json document(const std::string& text)
{
    auto json = Json::parse(text);
    for (const auto* field : { "tempoMap", "timeSignatures" }) {
        auto indexed = Json::object();
        for (auto& entry : json.at(field)) {
            const auto id = entry.at("id").get<Id>();
            indexed[id] = std::move(entry);
        }
        json[field] = std::move(indexed);
    }
    // The canonical file omits the false default. A toggle compares two booleans.
    for (auto& plugin : json.at("plugins"))
        if (!plugin.contains("bypassed")) plugin["bypassed"] = false;
    return json;
}

class ContextIndex {
public:
    explicit ContextIndex(const Project& project) : project_(project)
    {
        for (const auto& [id, clip] : project.midiClips) {
            (void) id;
            patternTracks_[clip.patternId].insert(clip.trackId);
        }
        for (const auto& [id, clip] : project.audioClips) {
            (void) id;
            assetTracks_[clip.assetHash].insert(clip.trackId);
        }
        for (const auto& [trackId, track] : project.tracks) {
            for (const auto& pluginId : track.pluginChain) pluginTracks_[pluginId].insert(trackId);
            for (const auto& [note, pad] : track.drumPads) assetTracks_[pad.assetHash].insert(trackId);
        }
    }

    MusicContext get(const MusicObject& object) const
    {
        MusicContext result;
        const auto& id = object.id;
        switch (object.kind) {
        case Kind::track: result.trackIds = { id }; break;
        case Kind::trackFolder: result.trackIds = tracksInFolder(project_, id); break;
        case Kind::audioAsset: result.assetHash = id; result.trackIds = tracks(assetTracks_, id); break;
        case Kind::audioClip: {
            const auto& clip = project_.audioClips.at(id);
            result.trackIds = { clip.trackId }; result.assetHash = clip.assetHash; result.position = clip.position; break;
        }
        case Kind::pattern:
        case Kind::note:
        case Kind::midiControl: {
            const auto& patternId = object.parentId ? *object.parentId : id;
            result.patternId = patternId; result.trackIds = tracks(patternTracks_, patternId);
            if (object.kind == Kind::note) result.position = project_.patterns.at(patternId).notes.at(id).position;
            if (object.kind == Kind::midiControl) result.position = project_.patterns.at(patternId).controls.at(id).position;
            break;
        }
        case Kind::midiClip: {
            const auto& clip = project_.midiClips.at(id);
            result.trackIds = { clip.trackId }; result.patternId = clip.patternId; result.position = clip.position; break;
        }
        case Kind::plugin:
            result.pluginId = id;
            result.trackIds = tracks(pluginTracks_, id);
            if (const auto& keyTrack = project_.plugins.at(id).sidechainSource) result.trackIds.push_back(*keyTrack);
            break;
        case Kind::route: {
            const auto& route = project_.routes.at(id);
            if (route.instrumentOutput) result.pluginId = route.instrumentOutput->pluginId;
            result.trackIds = { route.sourceTrackId };
            if (route.destinationTrackId) result.trackIds.push_back(*route.destinationTrackId);
            break;
        }
        case Kind::automationLane:
        case Kind::automationPoint: {
            const auto& lane = project_.automation.at(object.parentId ? *object.parentId : id);
            result.automationTarget = lane.target;
            if (lane.target == AutomationTarget::pluginParameter) {
                result.pluginId = lane.targetId; result.parameterId = lane.parameterId; result.trackIds = tracks(pluginTracks_, lane.targetId);
            } else result.trackIds = { lane.targetId };
            if (object.kind == Kind::automationPoint) result.position = lane.points.at(id).position;
            break;
        }
        case Kind::takeGroup: {
            const auto& group = project_.takeGroups.at(id);
            result.trackIds = { group.trackId };
            if (!group.sections.empty()) result.position = group.sections.front().begin;
            break;
        }
        case Kind::timelineMarker: result.position = project_.markers.at(id).position; break;
        case Kind::project:
        case Kind::tempoPoint:
        case Kind::timeSignature:
            break;
        }
        return result;
    }

private:
    using TrackIndex = std::map<std::string, std::set<Id>>;
    static std::vector<Id> tracks(const TrackIndex& index, const std::string& key)
    {
        const auto found = index.find(key);
        return found == index.end() ? std::vector<Id> {} : std::vector<Id>(found->second.begin(), found->second.end());
    }

    const Project& project_;
    TrackIndex patternTracks_, assetTracks_, pluginTracks_;
};

MusicUnit unit(Kind kind, const std::string& property, const std::optional<MusicContext>& context)
{
    using Unit = MusicUnit;
    if (kind == Kind::plugin && (property.starts_with("/parameters/") || property.starts_with("/parameterOverrides/")))
        return Unit::normalized;
    if (kind == Kind::automationPoint && property == "/value" && context && context->automationTarget) {
        switch (*context->automationTarget) {
        case AutomationTarget::trackGain: return Unit::decibels;
        case AutomationTarget::trackPan: return Unit::pan;
        case AutomationTarget::pluginParameter: return Unit::normalized;
        }
    }
    if (property.ends_with("Ticks") || property == "/ticksPerQuarter") return Unit::ticks;
    if (property.ends_with("Samples")) return Unit::samples;
    if (property.ends_with("Db")) return Unit::decibels;
    if (property == "/sampleRateHz") return Unit::hertz;
    if (property == "/bpm" || property == "/sourceBpm") return Unit::bpm;
    if (property == "/pitch") return Unit::midiPitch;
    if (property == "/velocity") return Unit::midiVelocity;
    if (property == "/pan") return Unit::pan;
    if (property == "/assetHash" || property == "/stateHash") return Unit::sha256;
    return Unit::none;
}

struct Collection {
    const char* field;
    Kind kind;
    const char* nestedField = nullptr;
    Kind nestedKind = Kind::project;
};
constexpr Collection collections[] {
    { "tracks", Kind::track }, { "assets", Kind::audioAsset }, { "audioClips", Kind::audioClip },
    { "patterns", Kind::pattern, "notes", Kind::note }, { "midiClips", Kind::midiClip }, { "plugins", Kind::plugin },
    { "routes", Kind::route }, { "automation", Kind::automationLane, "points", Kind::automationPoint },
    { "tempoMap", Kind::tempoPoint }, { "timeSignatures", Kind::timeSignature }, { "markers", Kind::timelineMarker }, { "takeGroups", Kind::takeGroup },
    { "trackFolders", Kind::trackFolder }
};

class Compare {
public:
    Compare(const Project& before, const Project& after) : before_(before), after_(after) {}

    std::vector<MusicChange> run(const Json& before, const Json& after, const Id& projectId)
    {
        for (const auto* field : { "name", "ticksPerQuarter", "sampleRateHz", "masterGainDb", "trackOrder", "musicalKey", "barOneTick" }) {
            const MusicObject object { Kind::project, projectId, {} };
            properties(object, "/" + std::string(field), child(&before, field), child(&after, field),
                ContextPair { before_.get(object), after_.get(object) });
        }

        for (const auto& collection : collections)
            objects(collection, child(&before, collection.field), child(&after, collection.field), {});
        return std::move(changes_);
    }

private:
    struct ContextPair { std::optional<MusicContext> before, after; };

    void objects(const Collection& collection, const Json* before, const Json* after, const std::optional<Id>& parent)
    {
        for (const auto& id : keys(before, after)) {
            const auto* a = child(before, id);
            const auto* b = child(after, id);
            if (equal(a, b)) continue;

            const MusicObject object { collection.kind, id, parent };
            auto context = ContextPair { a ? std::optional(before_.get(object)) : std::nullopt, b ? std::optional(after_.get(object)) : std::nullopt };
            if (collection.kind == Kind::tempoPoint || collection.kind == Kind::timeSignature) {
                if (a) context.before->position = Ticks { a->at("positionTicks").get<std::int64_t>() };
                if (b) context.after->position = Ticks { b->at("positionTicks").get<std::int64_t>() };
            }
            if (!a || !b) {
                emit(object, "", a, b, context);
                continue;
            }

            for (const auto& key : keys(a, b)) {
                if (collection.nestedField && key == collection.nestedField)
                    objects(Collection { collection.nestedField, collection.nestedKind }, child(a, key), child(b, key), id);
                else if (collection.kind == Kind::pattern && key == "controls")
                    objects(Collection { "controls", Kind::midiControl }, child(a, key), child(b, key), id);
                else if (key != "id")
                    properties(object, "/" + escape(key), child(a, key), child(b, key), context);
            }
        }
    }

    void properties(const MusicObject& object, const std::string& property, const Json* a, const Json* b, const ContextPair& context)
    {
        if (equal(a, b)) return;
        if (a && b && a->is_object() && b->is_object()) {
            for (const auto& key : keys(a, b)) properties(object, property + "/" + escape(key), child(a, key), child(b, key), context);
        } else emit(object, property, a, b, context);
    }

    void emit(const MusicObject& object, const std::string& property, const Json* a, const Json* b, const ContextPair& context)
    {
        const bool order = (object.kind == Kind::project && property == "/trackOrder") || (object.kind == Kind::track && property == "/pluginChain");
        const auto kind = !a ? MusicChangeKind::added : !b ? MusicChangeKind::removed : order ? MusicChangeKind::orderChanged : MusicChangeKind::modified;
        const bool opaque = object.kind == Kind::plugin && (property.empty() || property == "/format" || property == "/identifier" || property == "/stateHash");

        const auto value = [&](const Json* json, const std::optional<MusicContext>& side) {
            return MusicValue { json ? std::optional(json->dump()) : std::nullopt, side, json ? unit(object.kind, property, side) : MusicUnit::none };
        };
        changes_.push_back({ object, property, kind, value(a, context.before), value(b, context.after), opaque });
    }

    ContextIndex before_, after_;
    std::vector<MusicChange> changes_;
};

template<class Enum, std::size_t N> std::string_view name(Enum value, const std::string_view (&names)[N])
{
    const auto index = static_cast<std::size_t>(value);
    return index < N ? names[index] : std::string_view {};
}
}

MusicDiffResult diffMusicProjects(const Project& before, const Project& after)
{
    ValidationIssues issues;
    const auto a = writeProjectJson(before), b = writeProjectJson(after);
    const auto collect = [&](const ProjectWriteResult& result, const char* side) {
        if (const auto* errors = std::get_if<ValidationIssues>(&result))
            for (auto issue : *errors) { issue.path = std::string(side) + "/" + issue.path; issues.push_back(std::move(issue)); }
    };
    collect(a, "before"); collect(b, "after");

    if (!issues.empty()) return issues;
    if (before.id != after.id) return ValidationIssues { { "id", "project_identity_mismatch", "Projects must have the same stable ID" } };
    if (before == after) return std::vector<MusicChange> {};
    return Compare(before, after).run(document(std::get<std::string>(a)), document(std::get<std::string>(b)), before.id);
}

std::string_view musicName(MusicObjectKind value)
{
    static constexpr std::string_view names[] { "project", "track", "audioAsset", "audioClip", "pattern", "note", "midiClip",
        "plugin", "route", "automationLane", "automationPoint", "tempoPoint", "timeSignature", "midiControl", "timelineMarker", "takeGroup", "trackFolder" };
    return name(value, names);
}

std::string_view musicName(MusicChangeKind value)
{
    static constexpr std::string_view names[] { "added", "removed", "modified", "orderChanged" };
    return name(value, names);
}

std::string_view musicName(MusicUnit value)
{
    static constexpr std::string_view names[] { "", "ticks", "samples", "dB", "Hz", "BPM", "midiPitch", "midiVelocity", "pan", "normalized", "sha256" };
    return name(value, names);
}
}
