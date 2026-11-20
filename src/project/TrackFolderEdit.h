#pragma once

#include "ClipSelection.h"

namespace ayotbi::project {

struct TrackRow {
    Id id;
    int depth;
    bool folder;
};

[[nodiscard]] std::vector<TrackRow> arrangementTrackRows(const Project&);
[[nodiscard]] std::vector<Id> tracksInFolder(const Project&, const Id&);
[[nodiscard]] ClipEditPlan setTrackFolder(const Project&, const Id& track, std::optional<Id> folder);
[[nodiscard]] ClipEditPlan removeTrackFolder(const Project&, const Id& folder);
[[nodiscard]] std::set<Id> linkedClips(const Project&, const Id& clip);

enum class ClipEdge { start, end, fadeIn, fadeOut };

[[nodiscard]] std::optional<double> clipEdgeSeconds(const Project&, const Id& clip, ClipEdge);
[[nodiscard]] ClipEditPlan editLinkedClipEdge(const Project&, const Id& anchor, ClipEdge, double targetSeconds);

[[nodiscard]] ClipEditPlan splitClipsAt(const Project&, const std::set<Id>&, Ticks, const std::function<Id()>&);

}
