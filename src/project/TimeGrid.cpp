#include "TimeGrid.h"

#include <cmath>
#include <limits>

namespace ayotbi::project {

bool supportedMeter(int numerator, int denominator)
{
    return (denominator == 4 && (numerator == 3 || numerator == 4))
        || (denominator == 8 && numerator == 6);
}

std::optional<ValidationIssue> validatePlaybackTimeMap(const Project& project)
{
    if (project.tempoMap.size() != 1 || project.tempoMap.front().position.value != 0)
        return ValidationIssue { "tempoMap", "unsupported_time_map", "재생과 WAV 내보내기에는 곡 시작의 고정 템포가 필요합니다." };
    if (project.timeSignatures.size() != 1 || project.timeSignatures.front().position.value != 0)
        return ValidationIssue { "timeSignatures", "unsupported_time_map", "재생과 WAV 내보내기에는 곡 시작의 고정 박자표가 필요합니다." };

    const auto& meter = project.timeSignatures.front();
    if (!supportedMeter(meter.numerator, meter.denominator) || !gridStep(project, GridDivision::bar))
        return ValidationIssue { "timeSignatures", "unsupported_meter", "재생과 WAV 내보내기는 마디 길이가 정수 틱인 3/4, 4/4, 6/8을 지원합니다." };

    return std::nullopt;
}

std::variant<Apply, ValidationIssues> planMeterEdit(const Project& project, int numerator, int denominator)
{
    if (!supportedMeter(numerator, denominator) || project.timeSignatures.size() != 1
        || project.timeSignatures.front().position.value != 0)
        return ValidationIssues { { "timeSignatures", "unsupported_meter", "Select a constant 3/4, 4/4 or 6/8 meter" } };

    auto signatures = project.timeSignatures;
    signatures.front().numerator = numerator;
    signatures.front().denominator = denominator;
    return Apply { { SetTimeMap { project.tempoMap, std::move(signatures) } } };
}

std::optional<Ticks> gridStep(const Project& project, GridDivision division)
{
    const auto resolution = static_cast<std::int64_t>(project.ticksPerQuarter);
    if (resolution <= 0) return {};

    int divisor = 1;
    switch (division) {
        case GridDivision::off: return Ticks {};
        case GridDivision::bar: {
            if (project.timeSignatures.empty()) return {};
            const auto& meter = project.timeSignatures.front();
            if (meter.numerator <= 0 || meter.denominator <= 0) return {};

            const auto quarterTicks = resolution * 4;
            const auto barTicks = quarterTicks * meter.numerator;
            if (barTicks % meter.denominator != 0) return {};

            return Ticks { barTicks / meter.denominator };
        }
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
