#pragma once

#include "Project.h"

namespace ayotbi::project {

enum class MusicObjectKind {
    project, track, audioAsset, audioClip, pattern, note, midiClip,
    plugin, route, automationLane, automationPoint, tempoPoint, timeSignature, midiControl, timelineMarker, takeGroup, trackFolder
};
enum class MusicChangeKind { added, removed, modified, orderChanged };
enum class MusicUnit { none, ticks, samples, decibels, hertz, bpm, midiPitch, midiVelocity, pan, normalized, sha256 };

struct MusicObject {
    MusicObjectKind kind;
    Id id;
    std::optional<Id> parentId;
    bool operator==(const MusicObject&) const = default;
};

struct MusicContext {
    std::vector<Id> trackIds;
    std::optional<Id> patternId, pluginId;
    std::optional<std::string> assetHash, parameterId;
    std::optional<AutomationTarget> automationTarget;
    std::optional<Ticks> position;
    bool operator==(const MusicContext&) const = default;
};

struct MusicValue {
    std::optional<std::string> json;
    std::optional<MusicContext> context;
    MusicUnit unit = MusicUnit::none;
    bool operator==(const MusicValue&) const = default;
};

struct MusicChange {
    MusicObject object;
    // JSON Pointer relative to this musical object. Empty means the entire object.
    std::string property;
    MusicChangeKind kind;
    MusicValue before, after;
    bool opaquePluginState = false;
    bool operator==(const MusicChange&) const = default;
};

using MusicDiffResult = std::variant<std::vector<MusicChange>, ValidationIssues>;

[[nodiscard]] MusicDiffResult diffMusicProjects(const Project& before, const Project& after);
[[nodiscard]] std::string_view musicName(MusicObjectKind);
[[nodiscard]] std::string_view musicName(MusicChangeKind);
[[nodiscard]] std::string_view musicName(MusicUnit);

}
