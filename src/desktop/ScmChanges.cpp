#include "ScmChanges.h"

#include <map>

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

}
