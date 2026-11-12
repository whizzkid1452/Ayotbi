#pragma once

#include "Editor.h"

namespace ayotbi::project {

struct MoveAudioClip { Id clipId; Id trackId; Ticks position; };
struct TrimAudioClip { Id clipId; Ticks position; Samples sourceOffset; Samples sourceLength; };
struct SplitAudioClip { Id clipId; Id rightClipId; Ticks position; };
struct FadeAudioClip { Id clipId; Samples fadeIn; Samples fadeOut; };
struct GainAudioClip { Id clipId; double gainDb; };
using AudioClipEdit = std::variant<MoveAudioClip, TrimAudioClip, SplitAudioClip, FadeAudioClip, GainAudioClip>;
using AudioClipEditResult = std::variant<Apply, ValidationIssues>;

// Converts musical positions through the project's tempo map. Negative or
// unrepresentable positions are rejected rather than silently wrapping.
[[nodiscard]] double secondsAtTicks(const Project&, Ticks);
[[nodiscard]] std::optional<Ticks> ticksAtSeconds(const Project&, double);
[[nodiscard]] AudioClipEditResult planAudioClipEdit(const Project&, const AudioClipEdit&);
[[nodiscard]] AudioClipEditResult planAudioCrossfade(const Project&, const Id& first, const Id& second);

}
