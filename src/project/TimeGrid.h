#pragma once

#include "Editor.h"

namespace ayotbi::project {

enum class GridDivision { off = 1, bar, quarter, eighth, sixteenth, thirtySecond };

inline constexpr double minEditableBpm = 20.0;
inline constexpr double maxEditableBpm = 300.0;

[[nodiscard]] bool supportedMeter(int numerator, int denominator);
[[nodiscard]] std::optional<ValidationIssue> validatePlaybackTimeMap(const Project&);
[[nodiscard]] std::variant<Apply, ValidationIssues> planMeterEdit(const Project&, int numerator, int denominator);
// A zero step means free movement. An empty result means the division cannot be expressed in whole ticks.
[[nodiscard]] std::optional<Ticks> gridStep(const Project&, GridDivision);
[[nodiscard]] Ticks snapTicks(Ticks value, Ticks step);
[[nodiscard]] std::variant<Apply, ValidationIssues> planTempoEdit(const Project&, double bpm);

}
