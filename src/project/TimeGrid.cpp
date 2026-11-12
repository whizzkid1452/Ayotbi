#include "TimeGrid.h"

#include <cmath>
#include <limits>

namespace ayotbi::project {

std::optional<Ticks> gridStep(const Project& project, GridDivision division)
{
    const auto resolution = static_cast<std::int64_t>(project.ticksPerQuarter);
    if (resolution <= 0) return {};

    int divisor = 1;
    switch (division) {
        case GridDivision::off: return Ticks {};
        case GridDivision::bar: return Ticks { resolution * 4 };
        case GridDivision::quarter: break;
        case GridDivision::eighth: divisor = 2; break;
        case GridDivision::sixteenth: divisor = 4; break;
        case GridDivision::thirtySecond: divisor = 8; break;
        default: return {};
    }

    if (resolution % divisor != 0) return {};
    return Ticks { resolution / divisor };
}

Ticks snapTicks(Ticks value, Ticks step)
{
    if (step.value <= 0) return value;

    const auto remainder = value.value % step.value;
    const auto towardZero = value.value - remainder;
    const auto magnitude = remainder < 0 ? -remainder : remainder;
    if (magnitude < step.value - magnitude) return { towardZero };

    if (remainder < 0) {
        if (towardZero < std::numeric_limits<std::int64_t>::min() + step.value) return { towardZero };
        return { towardZero - step.value };
    }

    if (towardZero > std::numeric_limits<std::int64_t>::max() - step.value) return { towardZero };
    return { towardZero + step.value };
}

std::variant<Apply, ValidationIssues> planTempoEdit(const Project& project, double bpm)
{
    if (!std::isfinite(bpm) || bpm < minEditableBpm || bpm > maxEditableBpm)
        return ValidationIssues { { "tempoMap", "invalid_bpm", "BPM must be between 20 and 300" } };
    if (project.tempoMap.size() != 1 || project.tempoMap.front().position.value != 0)
        return ValidationIssues { { "tempoMap", "unsupported_time_map", "Tempo editing requires a single tempo at tick zero" } };

    auto tempo = project.tempoMap;
    tempo.front().bpm = bpm;
    return Apply { { SetTimeMap { std::move(tempo), project.timeSignatures } } };
}

}
