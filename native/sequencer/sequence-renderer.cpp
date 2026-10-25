#include "sequence-renderer.h"
#include <algorithm>
#include <cmath>

namespace ayotbi {
std::int64_t sequenceTickToFrame(int tick, double tempoBpm) {
  return static_cast<std::int64_t>(std::llround(tick * 48000.0 * 60.0 / (tempoBpm * 960.0)));
}

bool prepareSequenceEvents(PreparedSequence &sequence) {
  const auto &document = sequence.document;
  if (!std::isfinite(document.tempoBpm) || document.tempoBpm < 20 || document.tempoBpm > 300 ||
      document.clips.size() > sequenceMaximumClips)
    return false;
  sequence.loopFrames = sequenceTickToFrame(sequenceLengthTicks, document.tempoBpm);
  sequence.events.clear();
  const auto validSample = [](const auto &sample) {
    return !sample || (!sample->left.empty() && sample->left.size() <= 48000 * 120 &&
                      sample->left.size() == sample->right.size());
  };
  for (const auto &sample : sequence.pads)
    if (!validSample(sample)) return false;
  for (const auto &sample : sequence.clips)
    if (!validSample(sample)) return false;
  for (int pad = 0; pad < sequencePadCount; ++pad)
    for (int step = 0; step < sequenceStepCount; ++step) {
      const auto velocity = document.pads[pad].steps[step];
      if (!std::isfinite(velocity) || velocity < 0 || velocity > 1)
        return false;
      if (velocity > 0 && sequence.pads[pad])
        sequence.events.push_back({sequenceTickToFrame(step * sequenceStepTicks, document.tempoBpm), pad, -1, velocity});
    }
  for (size_t index = 0; index < document.clips.size(); ++index) {
    const auto &clip = document.clips[index];
    if (clip.track < 1 || clip.track >= sequenceTrackCount || clip.startTick < 0 ||
        clip.startTick >= sequenceLengthTicks || clip.lengthTicks < 1 ||
        clip.lengthTicks > sequenceLengthTicks - clip.startTick || !sequence.clips[index])
      return false;
    sequence.events.push_back({sequenceTickToFrame(clip.startTick, document.tempoBpm), -1, static_cast<int>(index), 1});
  }
  std::stable_sort(sequence.events.begin(), sequence.events.end(), [](const auto &left, const auto &right) {
    return left.frame < right.frame;
  });
  return true;
}

void SequenceRenderer::setGraph(std::unique_ptr<PreparedSequence> next) {
  const auto phase = graph ? static_cast<double>(position) / graph->loopFrames : 0.0;
  graph = std::move(next);
  reset();
  if (!graph)
    return;
  position = std::min(graph->loopFrames - 1,
                      static_cast<std::int64_t>(std::llround(phase * graph->loopFrames)));
  while (nextEvent < graph->events.size() && graph->events[nextEvent].frame < position)
    ++nextEvent;
  // 편집 중인 재생 위치를 유지할 때 이미 시작한 voice도 새 그래프에서 복원한다.
  for (size_t index = 0; index < nextEvent; ++index) {
    const auto &event = graph->events[index];
    const auto age = position - event.frame;
    if (event.pad >= 0) {
      const auto *sample = graph->pads[event.pad].get();
      const auto remaining = static_cast<std::int64_t>(sample->left.size()) - age;
      if (remaining > 0)
        pads[event.pad] = {sample, age, remaining, event.velocity, 0};
    } else {
      const auto &clip = graph->document.clips[event.clip];
      const auto remaining = sequenceTickToFrame(clip.startTick + clip.lengthTicks, graph->document.tempoBpm) - position;
      const auto *sample = graph->clips[event.clip].get();
      if (remaining > 0 && age < static_cast<std::int64_t>(sample->left.size()))
        clips[event.clip] = {sample, age, remaining, 1, clip.track};
    }
  }
}

void SequenceRenderer::reset() {
  position = 0;
  nextEvent = 0;
  pads = {};
  clips = {};
}

const SequenceDocument &SequenceRenderer::document() const {
  static const SequenceDocument empty;
  return graph ? graph->document : empty;
}

bool SequenceRenderer::hasContent() const {
  return graph && !graph->events.empty();
}

void SequenceRenderer::renderVoice(Voice &voice, TrackFrame &output) {
  if (!voice.sample || voice.remainingFrames <= 0 ||
      voice.position >= static_cast<std::int64_t>(voice.sample->left.size())) {
    voice.sample = nullptr;
    return;
  }
  const auto index = static_cast<size_t>(voice.position++);
  output[voice.track][0] += voice.sample->left[index] * voice.velocity;
  output[voice.track][1] += voice.sample->right[index] * voice.velocity;
  --voice.remainingFrames;
}

void SequenceRenderer::renderNextFrame(TrackFrame &output) {
  output = {};
  if (!graph || !graph->document.enabled)
    return;
  while (nextEvent < graph->events.size() && graph->events[nextEvent].frame == position) {
    const auto &event = graph->events[nextEvent++];
    if (event.pad >= 0) {
      const auto *sample = graph->pads[event.pad].get();
      pads[event.pad] = {sample, 0, static_cast<std::int64_t>(sample->left.size()), event.velocity, 0};
    } else {
      const auto &clip = graph->document.clips[event.clip];
      const auto end = sequenceTickToFrame(clip.startTick + clip.lengthTicks, graph->document.tempoBpm);
      clips[event.clip] = {graph->clips[event.clip].get(), 0, end - event.frame, 1, clip.track};
    }
  }
  for (auto &voice : pads)
    renderVoice(voice, output);
  for (auto &voice : clips)
    renderVoice(voice, output);
  if (++position == graph->loopFrames)
    reset();
}
} // namespace ayotbi
