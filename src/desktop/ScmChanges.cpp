#include "ScmChanges.h"

#include <nlohmann/json.hpp>

#include <map>
#include <set>
#include <tuple>

namespace ayotbi::desktop {
namespace {

using Kind = project::MusicObjectKind;

juce::String tr(const char* text) { return juce::String::fromUTF8(text); }

bool foldsIntoParent(Kind kind)
{
    return kind == Kind::note || kind == Kind::automationPoint || kind == Kind::midiControl;
}

Kind parentKind(Kind kind)
{
    return kind == Kind::automationPoint ? Kind::automationLane : Kind::pattern;
}

juce::String nameFromJson(const std::optional<std::string>& json)
{
    if (!json) return {};
    const auto parsed = juce::JSON::parse(juce::String::fromUTF8(json->c_str()));
    const auto name = parsed.getProperty("name", {});
    return name.isString() ? name.toString() : juce::String();
}

juce::String trackName(const project::Project& project, const project::Id& id)
{
    const auto found = project.tracks.find(id);
    return found == project.tracks.end() ? juce::String() : juce::String::fromUTF8(found->second.name.c_str());
}

juce::String contextTrack(const project::Project& project, const project::MusicChange& change)
{
    for (const auto* value : { &change.after, &change.before })
        if (value->context)
            for (const auto& id : value->context->trackIds)
                if (auto name = trackName(project, id); name.isNotEmpty()) return name;
    return {};
}

juce::String shortValue(const std::optional<std::string>& json)
{
    if (!json) return tr("없음");
    auto text = juce::String::fromUTF8(json->c_str()).unquoted();
    return text.length() > 24 ? text.substring(0, 23) + tr("…") : text;
}

}

juce::String objectKindName(project::MusicObjectKind kind)
{
    switch (kind) {
        case Kind::project: return tr("프로젝트 설정");
        case Kind::track: return tr("트랙");
        case Kind::audioAsset: return tr("오디오 파일");
        case Kind::audioClip: return tr("오디오 클립");
        case Kind::pattern: return tr("MIDI 패턴");
        case Kind::note: return tr("노트");
        case Kind::midiClip: return tr("MIDI 클립");
        case Kind::plugin: return tr("장치");
        case Kind::route: return tr("라우팅");
        case Kind::automationLane: return tr("자동화 레인");
        case Kind::automationPoint: return tr("자동화 포인트");
        case Kind::tempoPoint: return tr("템포");
        case Kind::timeSignature: return tr("박자");
        case Kind::midiControl: return tr("MIDI 컨트롤");
        case Kind::timelineMarker: return tr("마커");
        case Kind::takeGroup: return tr("테이크");
    }
    return {};
}

std::vector<ChangeRow> summariseChanges(const std::vector<project::MusicChange>& changes, const project::Project& current)
{
    std::map<std::pair<int, project::Id>, ChangeRow> rows;
    std::vector<std::pair<int, project::Id>> order;
    for (const auto& change : changes) {
        auto object = change.object;
        if (foldsIntoParent(object.kind) && object.parentId) object = { parentKind(object.kind), *object.parentId, {} };
        const std::pair key { static_cast<int>(object.kind), object.id };
        auto [entry, inserted] = rows.try_emplace(key);
        if (inserted) {
            entry->second.object = object;
            order.push_back(key);
        }
        entry->second.changes.push_back(change);
    }

    std::vector<ChangeRow> result;
    for (const auto& key : order) {
        auto row = std::move(rows.at(key));
        const auto& object = row.object;
        bool added = false, removed = false;
        juce::String name;
        for (const auto& change : row.changes) {
            if (change.object == object && change.property.empty()) {
                added = added || change.kind == project::MusicChangeKind::added;
                removed = removed || change.kind == project::MusicChangeKind::removed;
            }
            if (name.isEmpty() && change.object == object) name = nameFromJson(change.kind == project::MusicChangeKind::removed ? change.before.json : change.after.json);
        }
        row.letter = added ? 'A' : removed ? 'D' : 'M';

        const auto kindName = objectKindName(object.kind);
        const auto track = contextTrack(current, row.changes.front());
        if (object.kind == Kind::track) {
            row.label = name.isNotEmpty() ? name : trackName(current, object.id);
            row.description = kindName;
        } else if (object.kind == Kind::project || object.kind == Kind::tempoPoint || object.kind == Kind::timeSignature) {
            row.label = kindName;
        } else {
            row.label = name.isNotEmpty() ? name : track.isNotEmpty() ? track : kindName;
            row.description = kindName;
        }
        if (row.label.isEmpty()) row.label = kindName;

        const auto children = std::count_if(row.changes.begin(), row.changes.end(), [&](const auto& change) { return !(change.object == object); });
        if (children > 0) {
            const auto childName = object.kind == Kind::automationLane ? tr("포인트") : tr("노트·컨트롤");
            row.description += (row.description.isEmpty() ? juce::String() : tr(" · ")) + childName + " " + juce::String(static_cast<int>(children)) + tr("개 변경");
        }

        juce::StringArray lines;
        for (const auto& change : row.changes) {
            if (lines.size() == 8) { lines.add(tr("…")); break; }
            const auto property = change.property.empty() ? juce::String() : juce::String::fromUTF8(change.property.c_str()).trimCharactersAtStart("/");
            const auto subject = change.object == object ? (property.isEmpty() ? kindName : property) : objectKindName(change.object.kind);
            if (change.kind == project::MusicChangeKind::added) lines.add(subject + tr(" 추가"));
            else if (change.kind == project::MusicChangeKind::removed) lines.add(subject + tr(" 삭제"));
            else if (change.kind == project::MusicChangeKind::orderChanged) lines.add(subject + tr(" 순서 변경"));
            else lines.add(subject + ": " + shortValue(change.before.json) + tr(" → ") + shortValue(change.after.json));
        }
        row.detail = lines.joinIntoString("\n");
        result.push_back(std::move(row));
    }
    return result;
}

nlohmann::json summariseCommitChanges(const std::vector<project::MusicChange>& changes, bool firstCommit)
{
    using nlohmann::json;
    if (firstCommit)
        return { { "totalChanges", 1 }, { "groups", json::array({ { { "kind", "project" }, { "action", "added" }, { "count", 1 } } }) } };

    std::map<std::tuple<std::string_view, std::string_view, std::string_view>, std::size_t> counts;
    for (const auto& change : changes) {
        // The first segment is a schema field. Deeper segments can contain user-defined plugin parameter IDs.
        const auto relative = std::string_view(change.property).substr(change.property.empty() ? 0 : 1);
        const auto property = relative.substr(0, relative.find('/'));
        ++counts[{ project::musicName(change.object.kind), project::musicName(change.kind), property }];
    }

    constexpr std::size_t maxGroups = 32;
    auto groups = json::array();
    for (const auto& [key, count] : counts) {
        const auto& [kind, action, property] = key;
        auto group = json { { "kind", kind }, { "action", action }, { "count", count } };
        if (!property.empty()) group["property"] = property;
        groups.push_back(std::move(group));
        if (groups.size() == maxGroups) break;
    }

    return { { "totalChanges", changes.size() }, { "groups", std::move(groups) } };
}

namespace {

template <typename T, typename Key>
void revert(const std::map<Key, T>& head, const std::map<Key, T>& current, const Key& id, std::vector<project::Command>& commands)
{
    const auto before = head.find(id);
    const auto now = current.find(id);
    if (before != head.end() && now != current.end()) {
        if (!(before->second == now->second)) commands.push_back(project::Put<T> { id, before->second, project::PutMode::replace });
    } else if (before != head.end()) {
        commands.push_back(project::Put<T> { id, before->second });
    } else if (now != current.end()) {
        commands.push_back(project::Erase<T> { id });
    }
}

template <typename T, typename Key>
void revertAll(const std::map<Key, T>& head, const std::map<Key, T>& current, std::vector<project::Command>& commands)
{
    std::set<Key> ids;
    for (const auto& [id, value] : head) { (void) value; ids.insert(id); }
    for (const auto& [id, value] : current) { (void) value; ids.insert(id); }
    for (const auto& id : ids) revert(head, current, id, commands);
}

}

project::Apply planDiscard(const project::Project& head, const project::Project& current, const project::MusicObject& object)
{
    std::vector<project::Command> commands;
    const auto& id = object.id;
    switch (object.kind) {
        case Kind::track: {
            revert(head.tracks, current.tracks, id, commands);
            auto order = current.trackOrder;
            const auto present = std::find(order.begin(), order.end(), id);
            const auto recorded = std::find(head.trackOrder.begin(), head.trackOrder.end(), id);
            if (recorded != head.trackOrder.end() && present == order.end()) {
                const auto index = std::min(order.size(), static_cast<std::size_t>(std::distance(head.trackOrder.begin(), recorded)));
                order.insert(order.begin() + static_cast<std::ptrdiff_t>(index), id);
            } else if (recorded == head.trackOrder.end() && present != order.end()) {
                order.erase(present);
            }
            if (order != current.trackOrder) commands.push_back(project::SetTrackOrder { std::move(order) });
            break;
        }
        case Kind::audioAsset: revert(head.assets, current.assets, id, commands); break;
        case Kind::audioClip: revert(head.audioClips, current.audioClips, id, commands); break;
        case Kind::note:
        case Kind::midiControl:
            if (object.parentId) revert(head.patterns, current.patterns, *object.parentId, commands);
            break;
        case Kind::pattern: revert(head.patterns, current.patterns, id, commands); break;
        case Kind::midiClip: revert(head.midiClips, current.midiClips, id, commands); break;
        case Kind::plugin: revert(head.plugins, current.plugins, id, commands); break;
        case Kind::route: revert(head.routes, current.routes, id, commands); break;
        case Kind::automationPoint:
            if (object.parentId) revert(head.automation, current.automation, *object.parentId, commands);
            break;
        case Kind::automationLane: revert(head.automation, current.automation, id, commands); break;
        case Kind::timelineMarker: revert(head.markers, current.markers, id, commands); break;
        case Kind::takeGroup: revert(head.takeGroups, current.takeGroups, id, commands); break;
        case Kind::project:
            commands.push_back(project::SetSettings { head.name, head.ticksPerQuarter, head.sampleRateHz, head.masterGainDb });
            if (head.barOne != current.barOne)
                commands.push_back(project::SetTimeMap { head.tempoMap, head.timeSignatures, head.barOne });
            if (head.trackOrder != current.trackOrder) {
                // Order can only return when the same tracks exist; otherwise the editor rejects it with a reason.
                commands.push_back(project::SetTrackOrder { head.trackOrder });
            }
            break;
        case Kind::tempoPoint:
        case Kind::timeSignature:
            commands.push_back(project::SetTimeMap { head.tempoMap, head.timeSignatures, head.barOne });
            break;
    }
    return { std::move(commands) };
}

project::Apply planDiscardAll(const project::Project& head, const project::Project& current)
{
    std::vector<project::Command> commands;
    commands.push_back(project::SetSettings { head.name, head.ticksPerQuarter, head.sampleRateHz, head.masterGainDb });
    commands.push_back(project::SetTimeMap { head.tempoMap, head.timeSignatures, head.barOne });
    revertAll(head.tracks, current.tracks, commands);
    revertAll(head.assets, current.assets, commands);
    revertAll(head.audioClips, current.audioClips, commands);
    revertAll(head.patterns, current.patterns, commands);
    revertAll(head.midiClips, current.midiClips, commands);
    revertAll(head.plugins, current.plugins, commands);
    revertAll(head.routes, current.routes, commands);
    revertAll(head.automation, current.automation, commands);
    revertAll(head.markers, current.markers, commands);
    revertAll(head.takeGroups, current.takeGroups, commands);
    commands.push_back(project::SetTrackOrder { head.trackOrder });
    return { std::move(commands) };
}

}
