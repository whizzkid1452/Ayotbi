#pragma once

#include "Project.h"

#include <algorithm>
#include <limits>

namespace ayotbi::project {

template <typename Unit>
struct ClipWindow {
    Unit source;
    Unit playback;
    Unit length;
};

template <typename Unit>
[[nodiscard]] std::int64_t clipLoopLengthLimit(Unit cycle)
{
    const auto max = std::numeric_limits<std::int64_t>::max();
    return cycle.value > max / maxClipRepetitions ? max : cycle.value * maxClipRepetitions;
}

template <typename Unit>
[[nodiscard]] bool validClipLoop(Unit cycle, const ClipLoop<Unit>& loop)
{
    return cycle.value > 0 && loop.phase.value >= 0 && loop.phase < cycle && loop.length.value > 0
        && (loop.length.value - 1) / cycle.value < maxClipRepetitions;
}

template <typename Unit>
[[nodiscard]] ClipLoop<Unit> sliceClipLoop(Unit cycle, const ClipLoop<Unit>& loop, Unit offset, Unit length)
{
    auto shifted = offset.value % cycle.value;
    if (shifted < 0) shifted += cycle.value;

    const auto remaining = cycle.value - loop.phase.value;
    const auto phase = shifted < remaining ? loop.phase.value + shifted : shifted - remaining;
    return { { phase }, length };
}

// Source and playback positions are relative to the clip's stored source range and timeline start.
template <typename Unit, typename Visit>
void visitClipWindows(Unit cycle, std::optional<ClipLoop<Unit>> loop, Visit&& visit)
{
    if (!loop) {
        visit(ClipWindow<Unit> { {}, {}, cycle });
        return;
    }

    auto source = loop->phase.value;
    std::int64_t playback = 0;
    while (playback < loop->length.value) {
        const auto length = std::min(cycle.value - source, loop->length.value - playback);
        visit(ClipWindow<Unit> { { source }, { playback }, { length } });
        playback += length;
        source = 0;
    }
}

}
