#pragma once
#include <array>
#include <optional>
#include "../sample-dsp/sample-dsp.h"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ayotbi {
constexpr int sequencePadCount = 16;
constexpr int sequenceStepCount = 128;
constexpr int sequenceTrackCount = 8;
constexpr int sequenceLengthTicks = 30720;
constexpr int sequenceStepTicks = 240;
constexpr int sequenceMaximumClips = 128;

struct SequencePad {
  std::string assetId;
  std::array<float, sequenceStepCount> steps{};
  std::optional<SampleEdits> edits;
};
struct SequenceClip {
  std::string id, assetId;
  int track = 1, startTick = 0, lengthTicks = sequenceStepTicks;
  std::optional<SampleEdits> edits;
};
struct SequenceDocument {
  bool enabled = false;
  double tempoBpm = 120;
  std::array<SequencePad, sequencePadCount> pads;
  std::vector<SequenceClip> clips;
};
struct SequenceSample {
  std::vector<float> left, right;
};
struct PreparedSequence {
  SequenceDocument document;
  std::array<std::shared_ptr<const SequenceSample>, sequencePadCount> pads;
  std::array<std::shared_ptr<const SequenceSample>, sequenceMaximumClips> clips;
  struct Event {
    std::int64_t frame;
    int pad = -1, clip = -1;
    float velocity = 1;
  };
  std::vector<Event> events;
  std::int64_t loopFrames = 1;
};

std::int64_t sequenceTickToFrame(int tick, double tempoBpm);
bool prepareSequenceEvents(PreparedSequence &sequence);

// 그래프 교체는 장치 콜백을 제거한 상태에서만 수행한다.
// 렌더 호출은 이미 준비한 버퍼와 고정 크기 voice만 사용한다.
class SequenceRenderer {
public:
  using TrackFrame = std::array<std::array<float, 2>, sequenceTrackCount>;
  void setGraph(std::unique_ptr<PreparedSequence> next);
  void reset();
  std::unique_ptr<PreparedSequence> copyGraph() const { return graph ? std::make_unique<PreparedSequence>(*graph) : nullptr; }
  void renderNextFrame(TrackFrame &output);
  std::int64_t framePosition() const { return position; }
  std::int64_t loopLength() const { return graph ? graph->loopFrames : 1; }
  bool enabled() const { return graph && graph->document.enabled; }
  bool hasContent() const;
  const SequenceDocument &document() const;

private:
  struct Voice {
    const SequenceSample *sample = nullptr;
    std::int64_t position = 0, remainingFrames = 0;
    float velocity = 1;
    int track = 0;
  };
  void renderVoice(Voice &voice, TrackFrame &output);
  std::unique_ptr<PreparedSequence> graph;
  std::array<Voice, sequencePadCount> pads;
  std::array<Voice, sequenceMaximumClips> clips;
  std::int64_t position = 0;
  size_t nextEvent = 0;
};
} // namespace ayotbi
