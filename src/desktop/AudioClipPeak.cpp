#include "AudioClipPeak.h"
#include "project/ClipLoop.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <span>

namespace ayotbi::desktop {

storage::StoreResult<double> analyzeAudioClipPeak(const juce::File& file, const project::AudioClip& clip,
    const project::AudioAsset& asset, const std::function<bool()>& cancelled)
{
    const auto invalid = storage::StoreError { "audio_peak_range", "클립 원본이나 샘플 범위를 확인해주세요.", {} };
    auto stream = file.createInputStream();
    if (!stream) return invalid;

    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(stream.release(), true));
    const auto offset = clip.sourceOffset.value;
    const auto length = clip.sourceLength.value;
    if (!reader || !(std::abs(reader->sampleRate - asset.sampleRateHz) < 0.001) || reader->numChannels != static_cast<unsigned>(asset.channels)
        || reader->lengthInSamples != asset.length.value || offset < 0 || offset >= asset.length.value
        || length <= 0 || length > asset.length.value - offset
        || (clip.loop && !project::validClipLoop(clip.sourceLength, *clip.loop)))
        return invalid;

    // A repeated cycle cannot increase its own peak. A shorter loop can wrap at most once.
    struct Range { std::int64_t start, length; };
    std::array ranges { Range { offset, length }, Range { offset, 0 } };
    if (clip.loop && clip.loop->length.value < length) {
        const auto phase = clip.loop->phase.value;
        const auto first = std::min(clip.loop->length.value, length - phase);
        ranges = { Range { offset + phase, first }, Range { offset, clip.loop->length.value - first } };
    }

    constexpr int blockSize = 8192;
    juce::AudioBuffer<float> buffer(asset.channels, blockSize);
    float peak = 0.0f;
    for (const auto& range : ranges) {
        for (std::int64_t read = 0; read < range.length;) {
            if (cancelled && cancelled()) return storage::StoreError { "cancelled", "클립 피크 분석을 취소했습니다.", {} };
            const auto count = static_cast<int>(std::min<std::int64_t>(blockSize, range.length - read));
            if (!reader->read(buffer.getArrayOfWritePointers(), asset.channels, range.start + read, count))
                return storage::StoreError { "audio_peak_decode", "피크를 분석하는 중 원본 WAV를 읽지 못했습니다.", {} };

            for (int channel = 0; channel < asset.channels; ++channel) {
                for (const auto sample : std::span(buffer.getReadPointer(channel), static_cast<std::size_t>(count))) {
                    if (!std::isfinite(sample))
                        return storage::StoreError { "audio_peak_decode", "원본 WAV에 유효하지 않은 샘플이 있습니다.", {} };
                    peak = std::max(peak, std::abs(sample));
                }
            }
            read += count;
        }
    }

    if (peak <= 0.0f) return storage::StoreError { "audio_peak_silent", "선택한 클립 구간이 무음입니다.", {} };
    return static_cast<double>(peak);
}

}
