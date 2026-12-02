#pragma once

#include "Editor.h"

#include <array>

namespace ayotbi::project {

// Existing values are persisted in workspace preferences.
enum class GridDivision {
    off = 1, bar, quarter, eighth, sixteenth, thirtySecond,
    quarterTriplet, eighthTriplet, sixteenthTriplet, thirtySecondTriplet, adaptive
};

inline constexpr double minEditableBpm = 20.0;
inline constexpr double maxEditableBpm = 300.0;
inline constexpr int maxMeterNumerator = 32;
inline constexpr std::array meterDenominators { 1, 2, 4, 8, 16 };

[[nodiscard]] bool supportedMeter(int numerator, int denominator);
[[nodiscard]] std::optional<ValidationIssue> validatePlaybackTimeMap(const Project&);
struct BarPosition {
    Ticks start;
    Ticks length;
    std::int64_t index = 0;
};

enum class TimeMapKind { tempo, meter };

[[nodiscard]] std::optional<BarPosition> barAt(const Project&, Ticks);
[[nodiscard]] std::int64_t barNumber(const Project&, const BarPosition&);
[[nodiscard]] GridDivision adaptiveGridDivision(const Project&, double pixelsPerQuarter);
[[nodiscard]] GridDivision timelineGridDivision(const Project&, const BarPosition&, GridDivision, double pixelsPerSecond);
[[nodiscard]] Ticks snapTimelineTicks(const Project&, Ticks, GridDivision, double pixelsPerSecond = 0);
[[nodiscard]] std::variant<Apply, ValidationIssues> planMeterEdit(
    const Project&, int numerator, int denominator, Ticks position = {}, Id newId = {});
[[nodiscard]] std::variant<Apply, ValidationIssues> planRemoveTimePoint(const Project&, TimeMapKind, Ticks);
// A zero step means free movement. An empty result means the division cannot be expressed in whole ticks.
[[nodiscard]] std::optional<Ticks> gridStep(const Project&, GridDivision);
[[nodiscard]] Ticks snapTicks(Ticks value, Ticks step);
[[nodiscard]] std::variant<Apply, ValidationIssues> planTempoEdit(
    const Project&, double bpm, Ticks position = {}, Id newId = {});

}
