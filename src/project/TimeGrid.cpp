#include "TimeGrid.h"
#include "AudioClipEdit.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace ayotbi::project {

bool supportedMeter(int numerator, int denominator)
{
    return numerator > 0 && numerator <= maxMeterNumerator
        && std::ranges::find(meterDenominators, denominator) != meterDenominators.end();
}

namespace {

std::optional<Ticks> barLength(const Project& project, const TimeSignature& meter)
{
    if (project.ticksPerQuarter <= 0 || meter.numerator <= 0 || meter.denominator <= 0) return {};
    const auto ticks = static_cast<std::int64_t>(project.ticksPerQuarter) * 4;
    if (ticks % meter.denominator != 0) return {};

    const auto beat = ticks / meter.denominator;
    if (beat > std::numeric_limits<std::int64_t>::max() / meter.numerator) return {};
    return Ticks { beat * meter.numerator };
}

template <typename Point>
void upsertPoint(std::vector<Point>& map, Point point)
{
    const auto found = std::ranges::lower_bound(map, point.position, {}, &Point::position);
    if (found != map.end() && found->position == point.position) {
        point.id = found->id;
        *found = std::move(point);
    } else {
        map.insert(found, std::move(point));
    }
}

std::variant<Apply, ValidationIssues> timeMapEdit(Project candidate)
{
    if (auto issues = validateProject(candidate); !issues.empty()) return issues;
    if (auto issue = validatePlaybackTimeMap(candidate)) return ValidationIssues { std::move(*issue) };

    return Apply { { SetTimeMap { std::move(candidate.tempoMap), std::move(candidate.timeSignatures) } } };
}

}

std::optional<ValidationIssue> validatePlaybackTimeMap(const Project& project)
{
    if (project.tempoMap.empty() || project.tempoMap.front().position.value != 0)
        return ValidationIssue { "tempoMap", "missing_time_map", "곡 시작의 BPM이 필요합니다." };
    if (project.timeSignatures.empty() || project.timeSignatures.front().position.value != 0)
        return ValidationIssue { "timeSignatures", "missing_time_map", "곡 시작의 박자표가 필요합니다." };

    Ticks previousPosition {};
    std::optional<Ticks> previousLength;
    for (const auto& meter : project.timeSignatures) {
        if (!supportedMeter(meter.numerator, meter.denominator))
            return ValidationIssue { "timeSignatures", "unsupported_meter", "박자표 분자는 1~32, 분모는 1·2·4·8·16 중 하나여야 합니다." };

        const auto length = barLength(project, meter);
        if (!length)
            return ValidationIssue { "timeSignatures", "invalid_meter_grid", "프로젝트 해상도에서 박자표의 한 박을 온전한 tick으로 표현할 수 없습니다." };
        if (previousLength && (meter.position.value - previousPosition.value) % previousLength->value != 0)
            return ValidationIssue { "timeSignatures", "meter_off_bar", "박자표는 마디 시작에 있어야 합니다. 이후 박자표 위치도 확인해주세요." };

        previousPosition = meter.position;
        previousLength = length;
    }

    const auto last = std::max(project.tempoMap.back().position, project.timeSignatures.back().position);
    const auto seconds = secondsAtTicks(project, last);
    if (!std::isfinite(seconds) || seconds > 86400)
        return ValidationIssue { "tempoMap", "time_map_range", "BPM과 박자표 변경점은 곡 시작에서 24시간 안에 있어야 합니다." };

    return std::nullopt;
}

std::optional<BarPosition> barAt(const Project& project, Ticks position)
{
    if (position.value < 0 || project.timeSignatures.empty()) return {};

    std::int64_t index = 0;
    for (auto meter = project.timeSignatures.begin(); meter != project.timeSignatures.end(); ++meter) {
        const auto length = barLength(project, *meter);
        if (!length || position < meter->position) return {};

        const auto next = std::next(meter);
        if (next == project.timeSignatures.end() || position < next->position) {
            const auto offset = position.value - meter->position.value;
            return BarPosition { { position.value - offset % length->value }, *length, index + offset / length->value };
        }

        index += (next->position.value - meter->position.value) / length->value;
    }

    return {};
}

std::int64_t barNumber(const Project& project, const BarPosition& bar)
{
    const auto origin = barAt(project, project.barOne);
    return bar.index - (origin ? origin->index : 0) + 1;
}

GridDivision adaptiveGridDivision(const Project& project, double pixelsPerQuarter)
{
    constexpr double minimumGridPixels = 16.0;
    constexpr std::array choices { GridDivision::thirtySecond, GridDivision::sixteenth,
        GridDivision::eighth, GridDivision::quarter };
    if (!std::isfinite(pixelsPerQuarter) || pixelsPerQuarter <= 0) return GridDivision::bar;

    for (const auto division : choices) {
        const auto step = gridStep(project, division);
        if (step && pixelsPerQuarter * static_cast<double>(step->value) / project.ticksPerQuarter >= minimumGridPixels)
            return division;
    }
    return GridDivision::bar;
}

GridDivision timelineGridDivision(const Project& project, const BarPosition& bar, GridDivision division,
    double pixelsPerSecond)
{
    if (division != GridDivision::adaptive) return division;
    if (project.tempoMap.empty() || bar.start.value > std::numeric_limits<std::int64_t>::max() - bar.length.value)
        return GridDivision::bar;

    const Ticks end { bar.start.value + bar.length.value };
    auto next = std::ranges::upper_bound(project.tempoMap, bar.start, {}, &TempoPoint::position);
    auto fastest = next == project.tempoMap.begin() ? next->bpm : std::prev(next)->bpm;
    for (; next != project.tempoMap.end() && next->position < end; ++next)
        fastest = std::max(fastest, next->bpm);

    // Keep every displayed subdivision legible even when BPM changes inside the bar.
    return adaptiveGridDivision(project, pixelsPerSecond * 60.0 / fastest);
}

Ticks snapTimelineTicks(const Project& project, Ticks position, GridDivision division, double pixelsPerSecond)
{
    if (division == GridDivision::off) return position;

    const auto bar = barAt(project, position);
    if (!bar) return position;

    const auto resolved = timelineGridDivision(project, *bar, division, pixelsPerSecond);
    const auto step = resolved == GridDivision::bar ? bar->length : gridStep(project, resolved).value_or(Ticks {});
    if (step.value <= 0) return position;

    const auto offset = position.value - bar->start.value;
    auto nearest = snapTicks({ offset }, step).value;
    // The next bar line is a snap point even when the subdivision does not divide this bar evenly.
    if (nearest >= bar->length.value || bar->length.value - offset <= std::abs(nearest - offset))
        nearest = bar->length.value;
    if (nearest > std::numeric_limits<std::int64_t>::max() - bar->start.value) return position;
    return { bar->start.value + nearest };
}

std::variant<Apply, ValidationIssues> planMeterEdit(
    const Project& project, int numerator, int denominator, Ticks position, Id newId)
{
    auto candidate = project;
    upsertPoint(candidate.timeSignatures, TimeSignature { std::move(newId), position, numerator, denominator });
    return timeMapEdit(std::move(candidate));
}

std::variant<Apply, ValidationIssues> planRemoveTimePoint(const Project& project, TimeMapKind kind, Ticks position)
{
    if (position.value == 0)
        return ValidationIssues { { "timeMap", "initial_time_point", "곡 시작의 BPM과 박자표는 삭제할 수 없습니다." } };

    auto candidate = project;
    if (kind == TimeMapKind::tempo)
        std::erase_if(candidate.tempoMap, [position](const auto& point) { return point.position == position; });
    else
        std::erase_if(candidate.timeSignatures, [position](const auto& point) { return point.position == position; });

    return timeMapEdit(std::move(candidate));
}

std::optional<Ticks> gridStep(const Project& project, GridDivision division)
{
    const auto resolution = static_cast<std::int64_t>(project.ticksPerQuarter);
    if (resolution <= 0) return {};

    int multiplier = 1, divisor = 1;
    switch (division) {
        case GridDivision::off: return Ticks {};
        case GridDivision::bar:
        case GridDivision::adaptive:
            return project.timeSignatures.empty() ? std::nullopt : barLength(project, project.timeSignatures.front());
        case GridDivision::quarter: break;
        case GridDivision::eighth: divisor = 2; break;
        case GridDivision::sixteenth: divisor = 4; break;
        case GridDivision::thirtySecond: divisor = 8; break;
        case GridDivision::quarterTriplet: multiplier = 2; divisor = 3; break;
        case GridDivision::eighthTriplet: divisor = 3; break;
        case GridDivision::sixteenthTriplet: divisor = 6; break;
        case GridDivision::thirtySecondTriplet: divisor = 12; break;
        default: return {};
    }

    const auto numerator = resolution * multiplier;
    if (numerator % divisor != 0) return {};
    return Ticks { numerator / divisor };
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

std::variant<Apply, ValidationIssues> planTempoEdit(const Project& project, double bpm, Ticks position, Id newId)
{
    if (!std::isfinite(bpm) || bpm < minEditableBpm || bpm > maxEditableBpm)
        return ValidationIssues { { "tempoMap", "invalid_bpm", "BPM은 20~300 사이의 숫자를 입력해주세요." } };

    auto candidate = project;
    upsertPoint(candidate.tempoMap, TempoPoint { std::move(newId), position, bpm });
    return timeMapEdit(std::move(candidate));
}

}
