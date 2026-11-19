#include "AudioClipEdit.h"
#include "ClipLoop.h"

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
    const auto length = clip.playbackLength().value;
    clip.fadeIn.value = std::min(clip.fadeIn.value, length);
    clip.fadeOut.value = std::min(clip.fadeOut.value, length - clip.fadeIn.value);
}

double secondsAtMusicalTicks(const Project& project, long double ticks)
{
    if (!std::isfinite(ticks) || ticks < 0 || project.tempoMap.empty() || project.ticksPerQuarter <= 0)
        return std::numeric_limits<double>::quiet_NaN();
    long double seconds = 0;
    for (std::size_t index = 0; index < project.tempoMap.size(); ++index) {
        const auto& tempo = project.tempoMap[index];
        if (tempo.position.value >= ticks) break;
        const auto end = index + 1 < project.tempoMap.size()
            ? std::min(ticks, static_cast<long double>(project.tempoMap[index + 1].position.value)) : ticks;
        seconds += (end - tempo.position.value) * 60 / project.ticksPerQuarter / tempo.bpm;
    }
    return static_cast<double>(seconds);
}

long double musicalTicksAtSeconds(const Project& project, double seconds)
{
    const auto invalid = std::numeric_limits<long double>::quiet_NaN();
    if (!std::isfinite(seconds) || seconds < 0 || project.tempoMap.empty() || project.ticksPerQuarter <= 0) return invalid;
    long double remaining = seconds;
    for (std::size_t index = 0; index < project.tempoMap.size(); ++index) {
        const auto& tempo = project.tempoMap[index];
        if (!std::isfinite(tempo.bpm) || tempo.bpm <= 0) return invalid;
        if (index + 1 < project.tempoMap.size()) {
            const long double duration = static_cast<long double>(project.tempoMap[index + 1].position.value - tempo.position.value)
                * 60 / project.ticksPerQuarter / tempo.bpm;
            if (remaining > duration) { remaining -= duration; continue; }
        }
        return tempo.position.value + remaining * project.ticksPerQuarter * tempo.bpm / 60;
    }
    return invalid;
}

long double ticksPerSample(const Project& project, const AudioClip& clip, int sampleRate)
{
    return static_cast<long double>(*clip.sourceBpm) * project.ticksPerQuarter / (60.0L * sampleRate);
}

}

double secondsAtTicks(const Project& project, Ticks ticks)
{
    return secondsAtMusicalTicks(project, ticks.value);
}

std::optional<Ticks> ticksAtSeconds(const Project& project, double seconds)
{
    const auto ticks = musicalTicksAtSeconds(project, seconds);
    if (!std::isfinite(ticks) || ticks < 0 || ticks >= static_cast<long double>(std::numeric_limits<std::int64_t>::max()) - 1)
        return {};

    return Ticks { static_cast<std::int64_t>(std::round(ticks)) };
}

double audioClipSecondsAtSample(const Project& project, const AudioClip& clip, long double sample)
{
    const auto rate = project.assets.at(clip.assetHash).sampleRateHz;
    if (clip.sourceBpm)
        return secondsAtMusicalTicks(project, clip.position.value + sample * ticksPerSample(project, clip, rate));

    return secondsAtTicks(project, clip.position) + static_cast<double>(sample / rate);
}

long double audioClipSampleAtSeconds(const Project& project, const AudioClip& clip, double seconds)
{
    const auto rate = project.assets.at(clip.assetHash).sampleRateHz;
    if (clip.sourceBpm)
        return (musicalTicksAtSeconds(project, seconds) - clip.position.value) / ticksPerSample(project, clip, rate);

    return static_cast<long double>(seconds - secondsAtTicks(project, clip.position)) * rate;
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
        if constexpr (std::is_same_v<Operation, SplitAudioClip>) {
            if (operation.rightClipId.empty() || project.audioClips.contains(operation.rightClipId))
                return failure(operation.clipId, "duplicate_clip", "The right clip requires a fresh ID");
            const auto splitSample = audioClipSampleAtSeconds(project, clip, secondsAtTicks(project, operation.position));
            const auto length = clip.playbackLength().value;
            if (!std::isfinite(splitSample) || splitSample < 1 || splitSample >= length)
                return failure(operation.clipId, "invalid_split", "Split position must be strictly inside the clip");
            const auto leftLength = static_cast<std::int64_t>(std::round(splitSample));
            if (leftLength <= 0 || leftLength >= length)
                return failure(operation.clipId, "invalid_split", "Split must leave a sample on both sides");

            auto right = clip;
            right.position = operation.position;
            if (clip.loop) {
                right.loop = sliceClipLoop(clip.sourceLength, *clip.loop, Samples { leftLength }, Samples { length - leftLength });
                clip.loop->length = { leftLength };
            } else {
                right.sourceOffset.value += leftLength;
                right.sourceLength.value -= leftLength;
                clip.sourceLength.value = leftLength;
            }
            // Preserve only the original outer fades; a split adds no new fade.
            right.fadeIn.value = 0;
            clip.fadeOut.value = 0;
            fitFades(clip);
            fitFades(right);
            return Apply { { Put<AudioClip> { operation.clipId, clip, PutMode::replace }, Put<AudioClip> { operation.rightClipId, right } } };
        } else {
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
                if (operation.loop && !validClipLoop(operation.sourceLength, *operation.loop))
                    return failure(operation.clipId, "invalid_clip_loop", "오디오 반복 범위가 유효하지 않습니다.");

                clip.position = operation.position;
                clip.sourceOffset = operation.sourceOffset;
                clip.sourceLength = operation.sourceLength;
                clip.loop = operation.loop;
                fitFades(clip);
            } else if constexpr (std::is_same_v<Operation, FadeAudioClip>) {
                const auto length = clip.playbackLength().value;
                if (operation.fadeIn.value < 0 || operation.fadeOut.value < 0 || operation.fadeIn.value > length
                    || operation.fadeOut.value > length - operation.fadeIn.value)
                    return failure(operation.clipId, "invalid_fade", "Fade lengths must fit inside the audio clip");
                clip.fadeIn = operation.fadeIn; clip.fadeOut = operation.fadeOut;
            } else if constexpr (std::is_same_v<Operation, GainAudioClip>) {
                if (!std::isfinite(operation.gainDb) || operation.gainDb < -60 || operation.gainDb > 6)
                    return failure(operation.clipId, "invalid_clip_gain", "클립 게인은 -60~+6 dB로 입력해주세요.");
                clip.gainDb = operation.gainDb;
            } else if constexpr (std::is_same_v<Operation, AdjustAudioSample>) {
                if (operation.sourceBpm && !(*operation.sourceBpm >= minSampleBpm && *operation.sourceBpm <= maxSampleBpm))
                    return failure(operation.clipId, "invalid_sample_bpm", "원본 BPM을 20~300 사이로 입력해주세요.");
                if (operation.transposeSemitones < -maxSampleTranspose || operation.transposeSemitones > maxSampleTranspose)
                    return failure(operation.clipId, "invalid_sample_transpose", "전조는 -48~+48 반음 사이로 입력해주세요.");

                clip.sourceBpm = operation.sourceBpm;
                clip.transposeSemitones = operation.transposeSemitones;
            }

            return Apply { { Put<AudioClip> { operation.clipId, clip, PutMode::replace } } };
        }
    }, edit);
}

AudioClipEditResult planAudioCrossfade(const Project& project, const Id& first, const Id& second)
{
    auto left = project.audioClips.find(first);
    auto right = project.audioClips.find(second);
    if (left == project.audioClips.end() || right == project.audioClips.end() || left == right
        || left->second.trackId != right->second.trackId)
        return failure(first, "invalid_crossfade_selection", "같은 트랙의 오디오 클립 두 개를 선택해주세요.");

    if (left->second.position > right->second.position) std::swap(left, right);
    auto earlier = left->second;
    auto later = right->second;
    const auto leftAsset = project.assets.find(earlier.assetHash);
    const auto rightAsset = project.assets.find(later.assetHash);
    if (leftAsset == project.assets.end() || rightAsset == project.assets.end()
        || leftAsset->second.sampleRateHz <= 0 || rightAsset->second.sampleRateHz <= 0)
        return failure(first, "missing_asset", "클립의 원본 오디오를 확인해주세요.");

    const auto leftStart = audioClipSecondsAtSample(project, earlier, 0);
    const auto rightStart = audioClipSecondsAtSample(project, later, 0);
    const auto leftEnd = audioClipSecondsAtSample(project, earlier, earlier.playbackLength().value);
    const auto rightEnd = audioClipSecondsAtSample(project, later, later.playbackLength().value);
    if (!(leftStart < rightStart && rightStart < leftEnd && leftEnd < rightEnd))
        return failure(first, "invalid_crossfade_overlap", "앞 클립의 끝과 뒤 클립의 시작이 겹치는 구간이 필요합니다.");

    const auto fadeOut = std::round(earlier.playbackLength().value - audioClipSampleAtSeconds(project, earlier, rightStart));
    const auto fadeIn = std::round(audioClipSampleAtSeconds(project, later, leftEnd));
    if (fadeOut < 1 || fadeIn < 1 || fadeOut > earlier.playbackLength().value - earlier.fadeIn.value
        || fadeIn > later.playbackLength().value - later.fadeOut.value)
        return failure(first, "crossfade_conflicts_with_fade", "겹치는 구간과 기존 바깥쪽 페이드가 클립 길이 안에 있어야 합니다.");

    earlier.fadeOut.value = static_cast<std::int64_t>(fadeOut);
    later.fadeIn.value = static_cast<std::int64_t>(fadeIn);
    return Apply { { Put<AudioClip> { left->first, earlier, PutMode::replace },
        Put<AudioClip> { right->first, later, PutMode::replace } } };
}

}
