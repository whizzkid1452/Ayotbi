#include "AudioClipEdit.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <type_traits>

namespace ayotbi::project {
namespace {

AudioClipEditResult failure(const Id& id, const char* code, const char* message)
{
    return ValidationIssues { { "audioClips/" + id, code, message } };
}

void fitFades(AudioClip& clip)
{
    clip.fadeIn.value = std::min(clip.fadeIn.value, clip.sourceLength.value);
    clip.fadeOut.value = std::min(clip.fadeOut.value, clip.sourceLength.value - clip.fadeIn.value);
}

}

double secondsAtTicks(const Project& project, Ticks ticks)
{
    if (ticks.value < 0 || project.tempoMap.empty() || project.ticksPerQuarter <= 0)
        return std::numeric_limits<double>::quiet_NaN();
    long double seconds = 0;
    for (std::size_t index = 0; index < project.tempoMap.size(); ++index) {
        const auto& tempo = project.tempoMap[index];
        if (tempo.position.value >= ticks.value) break;
        const auto end = index + 1 < project.tempoMap.size()
            ? std::min(ticks.value, project.tempoMap[index + 1].position.value) : ticks.value;
        seconds += static_cast<long double>(end - tempo.position.value) * 60 / project.ticksPerQuarter / tempo.bpm;
    }
    return static_cast<double>(seconds);
}

std::optional<Ticks> ticksAtSeconds(const Project& project, double seconds)
{
    if (!std::isfinite(seconds) || seconds < 0 || project.tempoMap.empty() || project.ticksPerQuarter <= 0) return {};
    long double remaining = seconds;
    for (std::size_t index = 0; index < project.tempoMap.size(); ++index) {
        const auto& tempo = project.tempoMap[index];
        if (!std::isfinite(tempo.bpm) || tempo.bpm <= 0) return {};
        if (index + 1 < project.tempoMap.size()) {
            const long double duration = static_cast<long double>(project.tempoMap[index + 1].position.value - tempo.position.value)
                * 60 / project.ticksPerQuarter / tempo.bpm;
            if (remaining > duration) { remaining -= duration; continue; }
        }
        const long double ticks = tempo.position.value + remaining * project.ticksPerQuarter * tempo.bpm / 60;
        if (ticks < 0 || ticks >= static_cast<long double>(std::numeric_limits<std::int64_t>::max()) - 1) return {};
        return Ticks { static_cast<std::int64_t>(std::round(ticks)) };
    }
    return {};
}

AudioClipEditResult planAudioClipEdit(const Project& project, const AudioClipEdit& edit)
{
    return std::visit([&](const auto& operation) -> AudioClipEditResult {
        const auto found = project.audioClips.find(operation.clipId);
        if (found == project.audioClips.end()) return failure(operation.clipId, "missing_clip", "Audio clip is unavailable");
        auto clip = found->second;
        const auto asset = project.assets.find(clip.assetHash);
        if (asset == project.assets.end()) return failure(operation.clipId, "missing_asset", "Audio asset is unavailable");
        using Operation = std::decay_t<decltype(operation)>;
        if constexpr (std::is_same_v<Operation, MoveAudioClip>) {
            const auto target = project.tracks.find(operation.trackId);
            if (target == project.tracks.end() || target->second.kind != TrackKind::audio || operation.position.value < 0)
                return failure(operation.clipId, "invalid_destination", "Audio clips require an audio track and a nonnegative position");
            clip.trackId = operation.trackId; clip.position = operation.position;
        } else if constexpr (std::is_same_v<Operation, TrimAudioClip>) {
            if (operation.position.value < 0 || operation.sourceOffset.value < 0 || operation.sourceLength.value <= 0
                || operation.sourceOffset.value > asset->second.length.value
                || operation.sourceLength.value > asset->second.length.value - operation.sourceOffset.value)
                return failure(operation.clipId, "invalid_trim", "Trim range must remain inside the original audio asset");
            clip.position = operation.position; clip.sourceOffset = operation.sourceOffset; clip.sourceLength = operation.sourceLength;
            fitFades(clip);
        } else if constexpr (std::is_same_v<Operation, FadeAudioClip>) {
            if (operation.fadeIn.value < 0 || operation.fadeOut.value < 0 || operation.fadeIn.value > clip.sourceLength.value
                || operation.fadeOut.value > clip.sourceLength.value - operation.fadeIn.value)
                return failure(operation.clipId, "invalid_fade", "Fade lengths must fit inside the audio clip");
            clip.fadeIn = operation.fadeIn; clip.fadeOut = operation.fadeOut;
        } else if constexpr (std::is_same_v<Operation, SplitAudioClip>) {
            if (operation.rightClipId.empty() || project.audioClips.contains(operation.rightClipId))
                return failure(operation.clipId, "duplicate_clip", "The right clip requires a fresh ID");
            const double elapsed = secondsAtTicks(project, operation.position) - secondsAtTicks(project, clip.position);
            const long double splitSample = static_cast<long double>(elapsed) * asset->second.sampleRateHz;
            if (!std::isfinite(elapsed) || splitSample < 1 || splitSample >= clip.sourceLength.value)
                return failure(operation.clipId, "invalid_split", "Split position must be strictly inside the clip");
            const auto leftLength = static_cast<std::int64_t>(std::round(splitSample));
            if (leftLength <= 0 || leftLength >= clip.sourceLength.value)
                return failure(operation.clipId, "invalid_split", "Split must leave a sample on both sides");
            auto right = clip;
            right.position = operation.position;
            right.sourceOffset.value += leftLength;
            right.sourceLength.value -= leftLength;
            // Preserve only the original outer fades; a split adds no new fade.
            right.fadeIn.value = 0;
            clip.sourceLength.value = leftLength; clip.fadeOut.value = 0;
            fitFades(clip); fitFades(right);
            return Apply { { Put<AudioClip> { operation.clipId, clip, PutMode::replace }, Put<AudioClip> { operation.rightClipId, right } } };
        }
        return Apply { { Put<AudioClip> { operation.clipId, clip, PutMode::replace } } };
    }, edit);
}

}
