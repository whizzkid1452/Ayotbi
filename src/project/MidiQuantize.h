#pragma once

#include "Project.h"

#include <array>
#include <set>

namespace ayotbi::project {

inline constexpr std::size_t grooveStepCount = 16;
inline constexpr int maxGrooveOffset = 499;
using MidiGroove = std::array<int, grooveStepCount>; // Offset in thousandths of a grid step.

struct MidiQuantizeOptions {
    int strengthPercent = 100;
    int swingPercent = 50;
    int timingJitterPercent = 0;
    int velocityJitter = 0;
    std::uint32_t seed = 0;
    std::optional<MidiGroove> groove;
};

[[nodiscard]] std::optional<MidiGroove> extractMidiGroove(const Pattern&, const std::set<Id>& notes, Ticks grid);
[[nodiscard]] std::optional<ValidationIssue> quantizeMidiNotes(
    Pattern&, const std::set<Id>& notes, Ticks grid, const MidiQuantizeOptions&);

}
