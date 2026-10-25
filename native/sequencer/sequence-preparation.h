#pragma once
#include "sequence-renderer.h"
#include <functional>
#include <map>
#include <juce_audio_formats/juce_audio_formats.h>

namespace ayotbi {
using SequenceAssetResolver = std::function<juce::File(const juce::String &, juce::String &)>;
using SequenceSampleCache = std::map<std::string, std::shared_ptr<const SequenceSample>>;
constexpr std::int64_t sequenceMaximumPreparedBytes = 512 * 1024 * 1024;

std::string sequenceSampleCacheKey(const std::string &assetId, const std::optional<SampleEdits> &edits);
// 원본 하나씩 처리한다. 파일 읽기와 DSP를 수행하므로 worker에서 호출한다.
std::unique_ptr<PreparedSequence> buildSequenceGraph(const SequenceDocument &document,
  const SequenceAssetResolver &resolver, juce::String &error, const SequenceSampleCache &cache = {});
} // namespace ayotbi
