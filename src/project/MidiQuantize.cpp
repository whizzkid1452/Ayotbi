#include "MidiQuantize.h"
#include "TimeGrid.h"

#include <algorithm>
#include <cmath>
#include <random>

namespace ayotbi::project {
namespace {

constexpr auto perStep = 1000.0L;

long double gridTarget(Ticks position, Ticks step, const MidiQuantizeOptions& options)
{
    const auto index = static_cast<std::uint64_t>(position.value / step.value);
    auto nearest = static_cast<long double>(position.value);
    auto distance = std::numeric_limits<long double>::infinity();
    for (const int offset : { -1, 0, 1 }) {
        if (offset < 0 && index == 0) continue;
        const auto candidateIndex = offset < 0 ? index - 1 : index + static_cast<std::uint64_t>(offset);
        const auto phase = static_cast<long double>(candidateIndex % 2) * (options.swingPercent - 50) / 50;
        const auto groove = options.groove ? (*options.groove)[candidateIndex % grooveStepCount] / perStep : 0.0L;
        const auto candidate = std::max(0.0L, (static_cast<long double>(candidateIndex) + phase + groove) * step.value);
        const auto gap = std::abs(candidate - position.value);
        if (gap <= distance) {
            distance = gap;
            nearest = candidate;
        }
    }
    return nearest;
}

std::int64_t clampTick(long double tick, std::int64_t maximum)
{
    const auto rounded = std::round(tick);
    if (rounded <= 0.0L) return 0;
    if (rounded >= static_cast<long double>(maximum)) return maximum;
    return static_cast<std::int64_t>(rounded);
}

bool plainQuantize(const MidiQuantizeOptions& options)
{
    return options.strengthPercent == 100 && options.swingPercent == 50
        && options.timingJitterPercent == 0 && options.velocityJitter == 0 && !options.groove;
}

}

std::optional<MidiGroove> extractMidiGroove(const Pattern& pattern, const std::set<Id>& notes, Ticks grid)
{
    if (notes.empty() || grid.value <= 0) return {};

    std::array<long double, grooveStepCount> totals {};
    std::array<std::size_t, grooveStepCount> counts {};
    for (const auto& id : notes) {
        const auto note = pattern.notes.find(id);
        if (note == pattern.notes.end()) return {};

        const auto onGrid = snapTicks(note->second.position, grid);
        const auto phase = static_cast<std::size_t>((onGrid.value / grid.value) % grooveStepCount);
        totals[phase] += (static_cast<long double>(note->second.position.value) - onGrid.value) / grid.value;
        ++counts[phase];
    }

    MidiGroove groove {};
    for (std::size_t phase = 0; phase < groove.size(); ++phase) {
        if (counts[phase] > 0)
            groove[phase] = std::clamp(static_cast<int>(std::lround(totals[phase] * perStep / counts[phase])),
                -maxGrooveOffset, maxGrooveOffset);
    }
    return groove;
}

std::optional<ValidationIssue> quantizeMidiNotes(Pattern& pattern, const std::set<Id>& notes,
    Ticks grid, const MidiQuantizeOptions& options)
{
    if (grid.value <= 0) return ValidationIssue { {}, "invalid_grid", "퀀타이즈 격자를 선택해주세요." };
    if (options.strengthPercent < 0 || options.strengthPercent > 100
        || options.swingPercent < 50 || options.swingPercent > 75
        || options.timingJitterPercent < 0 || options.timingJitterPercent > 25
        || options.velocityJitter < 0 || options.velocityJitter > 24
        || (options.groove && std::ranges::any_of(*options.groove, [](int offset) {
            return offset < -maxGrooveOffset || offset > maxGrooveOffset;
        }))) {
        return ValidationIssue { {}, "invalid_quantize_options", "퀀타이즈 강도·스윙·휴머나이즈·그루브 범위를 확인해주세요." };
    }

    const bool plain = plainQuantize(options);
    std::mt19937 random(options.seed);
    std::uniform_int_distribution timing(-100, 100);
    std::uniform_int_distribution velocity(-options.velocityJitter, options.velocityJitter);
    for (const auto& id : notes) {
        auto& note = pattern.notes.at(id);
        const auto available = pattern.length.value - note.length.value;
        if (plain) {
            const auto snapped = snapTicks(note.position, grid);
            note.position = snapped.value <= available
                ? snapped : Ticks { note.position.value - note.position.value % grid.value };
            continue;
        }

        const auto target = gridTarget(note.position, grid, options);
        const auto weighted = note.position.value + (target - note.position.value) * options.strengthPercent / 100;
        const auto jitter = static_cast<long double>(grid.value) * timing(random) * options.timingJitterPercent / 10000;
        note.position.value = clampTick(weighted + jitter, available);
        note.velocity = std::clamp(note.velocity + velocity(random), 1, 127);
    }
    return {};
}

}
