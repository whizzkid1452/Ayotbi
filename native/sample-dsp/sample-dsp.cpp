#include "sample-dsp.h"
#include <algorithm>
#include <cmath>
#include <signalsmith-stretch/signalsmith-stretch.h>

namespace ayotbi {
int renderedSampleFrames(const SampleEdits &edits) {
  const auto count = (static_cast<double>(edits.endFrame) - edits.startFrame) * edits.timeStretch;
  if (!std::isfinite(count) || count < 0.5 || count > 48000 * 240)
    return 0;
  return static_cast<int>(std::llround(count));
}

std::string validateSampleEdits(const SampleEdits &edits, int originalFrames) {
  if (originalFrames <= 0 || originalFrames > 48000 * 120 || edits.startFrame < 0 ||
      edits.endFrame <= edits.startFrame || edits.endFrame > originalFrames)
    return "원본 안에서 시작과 끝을 선택해 주세요.";
  if (!std::isfinite(edits.gain) || edits.gain < 0 || edits.gain > 1 ||
      !std::isfinite(edits.pitchSemitones) || std::abs(edits.pitchSemitones) > 24 ||
      !std::isfinite(edits.timeStretch) || edits.timeStretch < 0.5 || edits.timeStretch > 2)
    return "볼륨 0-100%, 음정 -24-24반음, 길이 50-200% 범위가 필요합니다.";
  const auto frames = renderedSampleFrames(edits);
  if (frames == 0 || edits.fadeInFrames < 0 || edits.fadeOutFrames < 0 ||
      static_cast<std::int64_t>(edits.fadeInFrames) + edits.fadeOutFrames > frames)
    return "페이드 합계는 편집한 소리 길이를 넘을 수 없습니다.";
  return {};
}

SampleRenderResult renderSample(const SampleChannels &source, const SampleEdits &edits) {
  if (source.empty() || source.size() > 2)
    return {{}, "모노 또는 스테레오 샘플이 필요합니다."};
  const auto sourceFrames = static_cast<int>(source.front().size());
  if (auto error = validateSampleEdits(edits, sourceFrames); !error.empty())
    return {{}, error};
  for (const auto &channel : source) {
    if (channel.size() != source.front().size())
      return {{}, "채널 길이가 다릅니다."};
    if (!std::all_of(channel.begin(), channel.end(), [](float value) { return std::isfinite(value); }))
      return {{}, "유한하지 않은 오디오 값은 편집할 수 없습니다."};
  }
  const auto regionFrames = edits.endFrame - edits.startFrame;
  const auto outputFrames = renderedSampleFrames(edits);
  SampleChannels region(source.size(), std::vector<float>(regionFrames));
  for (size_t channel = 0; channel < source.size(); ++channel)
    for (int frame = 0; frame < regionFrames; ++frame)
      region[channel][frame] = source[channel][edits.reversed ? edits.endFrame - frame - 1
                                                           : edits.startFrame + frame];
  SampleChannels output;
  if (edits.pitchSemitones == 0 && edits.timeStretch == 1) {
    output = std::move(region);
  } else {
    signalsmith::stretch::SignalsmithStretch<float> stretch(0);
    stretch.presetDefault(static_cast<int>(source.size()), 48000);
    stretch.setTransposeSemitones(static_cast<float>(edits.pitchSemitones));
    // exact() needs enough analysis context, including for very short one-shots.
    // Silence on both sides provides that context; crop it from the final result.
    const int padding = stretch.blockSamples() * 2;
    const int paddedFrames = regionFrames + padding * 2;
    const int paddedOutputFrames = static_cast<int>(std::llround(paddedFrames * edits.timeStretch));
    const int outputOffset = static_cast<int>(std::llround(padding * edits.timeStretch));
    SampleChannels padded(source.size(), std::vector<float>(paddedFrames));
    SampleChannels processed(source.size(), std::vector<float>(paddedOutputFrames));
    for (size_t channel = 0; channel < source.size(); ++channel)
      std::copy(region[channel].begin(), region[channel].end(), padded[channel].begin() + padding);
    if (!stretch.exact(padded, paddedFrames, processed, paddedOutputFrames))
      return {{}, "음정과 길이 변환에 실패했습니다."};
    output.assign(source.size(), std::vector<float>(outputFrames));
    for (size_t channel = 0; channel < source.size(); ++channel)
      std::copy_n(processed[channel].begin() + outputOffset, outputFrames, output[channel].begin());
  }
  for (auto &channel : output) {
    for (int frame = 0; frame < outputFrames; ++frame) {
      auto envelope = edits.gain;
      if (edits.fadeInFrames > 0 && frame < edits.fadeInFrames)
        envelope *= edits.fadeInFrames == 1 ? 0 : frame / static_cast<double>(edits.fadeInFrames - 1);
      if (edits.fadeOutFrames > 0 && frame >= outputFrames - edits.fadeOutFrames)
        envelope *= edits.fadeOutFrames == 1 ? 0 : (outputFrames - frame - 1) /
                                                     static_cast<double>(edits.fadeOutFrames - 1);
      channel[frame] = static_cast<float>(channel[frame] * envelope);
      if (!std::isfinite(channel[frame]))
        return {{}, "오디오 변환 결과가 잘못됐습니다."};
    }
  }
  return {std::move(output), {}};
}
} // namespace ayotbi
