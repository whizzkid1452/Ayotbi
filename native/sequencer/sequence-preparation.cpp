#include "sequence-preparation.h"
#include <bit>
#include <cmath>
#include <sstream>
#include <juce_cryptography/juce_cryptography.h>

namespace ayotbi {
std::string sequenceSampleCacheKey(const std::string &assetId, const std::optional<SampleEdits> &edits) {
  if (!edits) return assetId + ":raw";
  const auto &value = *edits;
  std::ostringstream key;
  key << assetId << ':' << value.startFrame << ':' << value.endFrame << ':' << value.reversed << ':'
      << value.fadeInFrames << ':' << value.fadeOutFrames << ':' << std::hex
      << std::bit_cast<std::uint64_t>(value.gain) << ':' << std::bit_cast<std::uint64_t>(value.pitchSemitones)
      << ':' << std::bit_cast<std::uint64_t>(value.timeStretch);
  return key.str();
}

std::unique_ptr<PreparedSequence> buildSequenceGraph(const SequenceDocument &document,
  const SequenceAssetResolver &resolver, juce::String &error, const SequenceSampleCache &cache) {
  error.clear();
  if (document.clips.size() > sequenceMaximumClips || !std::isfinite(document.tempoBpm) ||
      document.tempoBpm < 20 || document.tempoBpm > 300) {
    error = juce::String::fromUTF8("패턴 범위가 잘못됐습니다.");
    return {};
  }
  auto graph = std::make_unique<PreparedSequence>();
  graph->document = document;
  struct Region {
    std::string assetId, key;
    std::optional<SampleEdits> edits;
  };
  std::map<std::string, Region> regions;
  auto add = [&](const std::string &id, const std::optional<SampleEdits> &edits) {
    if (!id.empty()) {
      const auto key = sequenceSampleCacheKey(id, edits);
      regions.try_emplace(key, Region{id, key, edits});
    }
  };
  for (const auto &pad : document.pads) add(pad.assetId, pad.edits);
  for (const auto &clip : document.clips) add(clip.assetId, clip.edits);
  SequenceSampleCache prepared;
  std::map<std::string, std::vector<Region>> missingByAsset;
  std::int64_t preparedBytes = 0;
  for (const auto &[key, region] : regions) {
    const auto found = cache.find(key);
    if (found == cache.end()) {
      missingByAsset[region.assetId].push_back(region);
      continue;
    }
    const auto &sample = found->second;
    if (!sample || sample->left.empty() || sample->left.size() != sample->right.size()) {
      error = juce::String::fromUTF8("패턴 소리 캐시가 잘못됐습니다.");
      return {};
    }
    preparedBytes += static_cast<std::int64_t>(sample->left.size()) * 2 * sizeof(float);
    prepared[key] = sample;
  }
  if (preparedBytes > sequenceMaximumPreparedBytes) {
    error = juce::String::fromUTF8("패턴 소리 메모리 한도 512MB를 초과했습니다.");
    return {};
  }
  for (const auto &[id, assetRegions] : missingByAsset) {
    if (!resolver) {
      error = juce::String::fromUTF8("프로젝트 원본 보관소를 연결해 주세요.");
      return {};
    }
    const auto file = resolver(juce::String(id), error);
    if (error.isNotEmpty()) return {};
    if (id.size() != 64 || file.getSize() <= 0 || file.getSize() > 64 * 1024 * 1024 ||
        juce::SHA256(file).toHexString() != juce::String(id)) {
      error = juce::String::fromUTF8("패턴 원본이 없거나 체크섬이 다릅니다.");
      return {};
    }
    juce::WavAudioFormat format;
    std::unique_ptr<juce::AudioFormatReader> reader(format.createReaderFor(file.createInputStream().release(), true));
    if (!reader || reader->sampleRate != 48000 || reader->numChannels < 1 || reader->numChannels > 2 ||
        reader->lengthInSamples <= 0 || reader->lengthInSamples > 48000 * 120) {
      error = juce::String::fromUTF8("패턴에 사용할 48kHz 원본을 읽지 못했습니다.");
      return {};
    }
    const auto sourceFrames = static_cast<int>(reader->lengthInSamples);
    for (const auto &region : assetRegions) {
      const auto edits = region.edits.value_or(SampleEdits{.endFrame = sourceFrames});
      const auto validation = validateSampleEdits(edits, sourceFrames);
      if (!validation.empty()) {
        error = juce::String::fromUTF8(validation.c_str());
        return {};
      }
      preparedBytes += static_cast<std::int64_t>(renderedSampleFrames(edits)) * 2 * sizeof(float);
      if (preparedBytes > sequenceMaximumPreparedBytes) {
        error = juce::String::fromUTF8("패턴 소리 메모리 한도 512MB를 초과했습니다.");
        return {};
      }
    }
    juce::AudioBuffer<float> source(2, sourceFrames);
    if (!reader->read(&source, 0, sourceFrames, 0, true, true)) {
      error = juce::String::fromUTF8("패턴 원본 오디오를 읽지 못했습니다.");
      return {};
    }
    SampleChannels originals(2);
    for (int channel = 0; channel < 2; ++channel) {
      const auto *start = source.getReadPointer(reader->numChannels == 1 ? 0 : channel);
      originals[channel].assign(start, start + sourceFrames);
    }
    source.setSize(0, 0);
    for (const auto &region : assetRegions) {
      auto rendered = renderSample(originals, region.edits.value_or(SampleEdits{.endFrame = sourceFrames}));
      if (!rendered.error.empty()) {
        error = juce::String::fromUTF8(rendered.error.c_str());
        return {};
      }
      auto sample = std::make_shared<SequenceSample>();
      sample->left = std::move(rendered.channels[0]);
      sample->right = std::move(rendered.channels[1]);
      prepared[region.key] = std::move(sample);
    }
  }
  for (int index = 0; index < sequencePadCount; ++index) {
    const auto &pad = document.pads[index];
    if (!pad.assetId.empty()) graph->pads[index] = prepared.at(sequenceSampleCacheKey(pad.assetId, pad.edits));
  }
  for (size_t index = 0; index < document.clips.size(); ++index) {
    const auto &clip = document.clips[index];
    graph->clips[index] = prepared.at(sequenceSampleCacheKey(clip.assetId, clip.edits));
  }
  if (!prepareSequenceEvents(*graph)) {
    error = juce::String::fromUTF8("패턴의 범위와 원본을 확인해 주세요.");
    return {};
  }
  return graph;
}
} // namespace ayotbi
