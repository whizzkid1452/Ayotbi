#pragma once

#include "Editor.h"

namespace ayotbi::project {

struct MoveAudioClip { Id clipId; Id trackId; Ticks position; };
struct TrimAudioClip {
    Id clipId;
    Ticks position;
    Samples sourceOffset;
    Samples sourceLength;
    std::optional<ClipLoop<Samples>> loop {};
};
struct SplitAudioClip { Id clipId; Id rightClipId; Ticks position; };
struct FadeAudioClip { Id clipId; Samples fadeIn; Samples fadeOut; };
struct GainAudioClip { Id clipId; double gainDb; };
struct AdjustAudioSample { Id clipId; std::optional<double> sourceBpm; int transposeSemitones; };
using AudioClipEdit = std::variant<MoveAudioClip, TrimAudioClip, SplitAudioClip, FadeAudioClip, GainAudioClip, AdjustAudioSample>;
using AudioClipEditResult = std::variant<Apply, ValidationIssues>;

// Converts musical positions through the project's tempo map. Negative or
// unrepresentable positions are rejected rather than silently wrapping.
[[nodiscard]] double secondsAtTicks(const Project&, Ticks);
[[nodiscard]] std::optional<Ticks> ticksAtSeconds(const Project&, double);

// The sample coordinate is relative to the start of the clip's visible source window.
[[nodiscard]] double audioClipSecondsAtSample(const Project&, const AudioClip&, long double sample);
[[nodiscard]] long double audioClipSampleAtSeconds(const Project&, const AudioClip&, double seconds);
[[nodiscard]] AudioClipEditResult planAudioClipEdit(const Project&, const AudioClipEdit&);
[[nodiscard]] AudioClipEditResult planAudioCrossfade(const Project&, const Id& first, const Id& second);

}
