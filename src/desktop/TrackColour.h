#pragma once

#include "WorkspaceColours.h"
#include "project/Project.h"

#include <algorithm>

namespace ayotbi::desktop {

// The palette index of a track: its stored colour, or its position when the project has not pinned one.
[[nodiscard]] inline std::size_t trackColourIndex(const project::Project& project, const project::Id& id)
{
    const auto track = project.tracks.find(id);
    if (track != project.tracks.end() && track->second.colour) return static_cast<std::size_t>(*track->second.colour);
    const auto& order = project.trackOrder;
    return static_cast<std::size_t>(std::distance(order.begin(), std::find(order.begin(), order.end(), id)));
}

[[nodiscard]] inline juce::Colour trackColourOf(const project::Project& project, const project::Id& id)
{
    return workspaceColours::trackColour(trackColourIndex(project, id));
}

inline const char* const trackColourNames[project::trackColourCount] {
    "청록", "라벤더", "살구", "하늘", "산호", "연두", "노랑", "파랑", "자주", "남보라", "주황", "초록", "모래", "옥색", "분홍", "회색"
};

}
