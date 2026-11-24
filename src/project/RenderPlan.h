#pragma once

#include "AudioClipEdit.h"

namespace ayotbi::project {

enum class RenderFormat { wav, aiff, flac };

struct MixingStems {
    Id sourceTrackId;
    Id returnBusId;
    bool operator==(const MixingStems&) const = default;
};

struct RenderSettings {
    double beginSeconds = 0, endSeconds = 0;
    int sampleRateHz = 48000, bitDepth = 24, channels = 2, blockSize = 512;
    int timeoutSeconds = 900;
    std::vector<Id> stems;
    double tailSeconds = 0.0;
    bool normalisePeak = false;
    bool dither = false;
    RenderFormat format = RenderFormat::wav;
    bool includeMix = true;
    std::optional<MixingStems> mixingStems {};
    [[nodiscard]] std::optional<Id> trackForOutput(std::size_t index) const
    {
        if (mixingStems) return index == 2 ? mixingStems->returnBusId : mixingStems->sourceTrackId;
        if (includeMix && index == 0) return {};
        return stems.at(index - (includeMix ? 1 : 0));
    }
    bool operator==(const RenderSettings&) const = default;
    [[nodiscard]] std::size_t outputCount() const { return mixingStems ? 3 : stems.size() + (includeMix ? 1 : 0); }
};

struct RenderPlan {
    RenderSettings settings;
    std::int64_t firstFrame = 0, frames = 0;
    std::uintmax_t estimatedBytes = 0;
};

[[nodiscard]] double projectEndSeconds(const Project&);
[[nodiscard]] std::variant<RenderPlan, ValidationIssues> planRender(const Project&, const RenderSettings&);
void isolateRenderRouting(Project&, const Id&);
[[nodiscard]] Project isolateRenderTrack(const Project&, const Id&);
[[nodiscard]] Project isolateMixingStem(const Project&, const Id&);

}
