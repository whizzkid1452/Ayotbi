#pragma once

#include "ClipSelection.h"
#include "RenderPlan.h"

namespace ayotbi::project {

struct PreFaderRender {
    Project project;
    RenderPlan plan;
    Ticks position;
};

using TrackRenderPlan = std::variant<PreFaderRender, ValidationIssues>;

struct BouncedTrack {
    Id track;
    Id clip;
    std::string hash;
    AudioAsset asset;
    Ticks position;
};

[[nodiscard]] TrackRenderPlan planPreFaderRender(const Project&, const Id& track);
[[nodiscard]] ClipEditPlan applyTrackBounce(const Project& source, const Project& renderedSource, const std::vector<BouncedTrack>&);

}
