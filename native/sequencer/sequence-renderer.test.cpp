#include "sequence-renderer.h"
#include <cassert>
#include <cmath>
#include <iostream>

using namespace ayotbi;

std::shared_ptr<SequenceSample> impulse(int frames = 1) {
  auto sample = std::make_shared<SequenceSample>();
  sample->left.assign(frames, 1);
  sample->right.assign(frames, 0.5f);
  return sample;
}

void stepClockDoesNotAccumulateRoundingError() {
  auto graph = std::make_unique<PreparedSequence>();
  graph->document.enabled = true;
  graph->document.tempoBpm = 123.45;
  graph->pads[0] = impulse();
  for (auto &step : graph->document.pads[0].steps) step = 1;
  assert(prepareSequenceEvents(*graph));
  const auto loop = graph->loopFrames;
  SequenceRenderer renderer;
  renderer.setGraph(std::move(graph));
  SequenceRenderer::TrackFrame frame;
  int impulses = 0;
  for (std::int64_t index = 0; index < loop * 2; ++index) {
    renderer.renderNextFrame(frame);
    if (frame[0][0] > 0) {
      const auto step = impulses % sequenceStepCount;
      const auto cycle = impulses / sequenceStepCount;
      assert(index == cycle * loop + sequenceTickToFrame(step * sequenceStepTicks, 123.45));
      assert(frame[0][1] == 0.5f);
      ++impulses;
    }
  }
  assert(impulses == 256);
  assert(renderer.framePosition() == 0);
}

void padsRetriggerAndTracksRemainSeparate() {
  auto graph = std::make_unique<PreparedSequence>();
  graph->document.enabled = true;
  graph->pads[0] = impulse(7000);
  graph->document.pads[0].steps[0] = 1;
  graph->document.pads[0].steps[1] = 0.25f;
  graph->document.clips.push_back({"clip-1", "asset", 7, 240, 240});
  graph->clips[0] = impulse(10000);
  assert(prepareSequenceEvents(*graph));
  SequenceRenderer renderer;
  renderer.setGraph(std::move(graph));
  SequenceRenderer::TrackFrame frame;
  double leftEnergy = 0;
  for (int index = 0; index <= 12000; ++index) {
    renderer.renderNextFrame(frame);
    leftEnergy += std::abs(frame[0][0]) + std::abs(frame[7][0]);
    if (index == 5999) assert(frame[0][0] == 1 && frame[7][0] == 0);
    if (index == 6000) assert(frame[0][0] == 0.25f && frame[7][0] == 1);
    if (index == 11999) assert(frame[7][0] == 1);
    if (index == 12000) assert(frame[7][0] == 0);
    for (int track = 1; track < 7; ++track)
      assert(frame[track][0] == 0 && frame[track][1] == 0);
  }
  assert(leftEnergy > 13000);
}

void rangeValidationAndModeAreExplicit() {
  PreparedSequence invalid;
  invalid.document.tempoBpm = 301;
  assert(!prepareSequenceEvents(invalid));
  invalid.document.tempoBpm = 20;
  invalid.document.pads[0].steps[127] = std::nanf("");
  assert(!prepareSequenceEvents(invalid));
  invalid.document.pads[0].steps[127] = 0;
  invalid.document.clips.push_back({"bad", "asset", 0, 0, 1});
  invalid.clips[0] = impulse();
  assert(!prepareSequenceEvents(invalid));
  invalid.document.clips[0].track = 1;
  invalid.document.clips[0].startTick = sequenceLengthTicks - 1;
  invalid.document.clips[0].lengthTicks = 2;
  assert(!prepareSequenceEvents(invalid));
  auto graph = std::make_unique<PreparedSequence>();
  graph->pads[0] = impulse();
  graph->document.pads[0].steps[0] = 1;
  assert(prepareSequenceEvents(*graph));
  SequenceRenderer renderer;
  renderer.setGraph(std::move(graph));
  SequenceRenderer::TrackFrame frame;
  renderer.renderNextFrame(frame);
  assert(frame[0][0] == 0);
  assert(renderer.framePosition() == 0);
}

void editingKeepsTheCurrentMusicalPositionAndVoice() {
  auto build = [] {
    auto graph = std::make_unique<PreparedSequence>();
    graph->document.enabled = true;
    graph->pads[0] = impulse(48000);
    graph->document.pads[0].steps[0] = 0.75f;
    graph->document.clips.push_back({"clip", "asset", 1, 0, 3840});
    graph->clips[0] = impulse(48000);
    assert(prepareSequenceEvents(*graph));
    return graph;
  };
  SequenceRenderer renderer;
  renderer.setGraph(build());
  SequenceRenderer::TrackFrame frame;
  for (int index = 0; index < 24000; ++index) renderer.renderNextFrame(frame);
  renderer.setGraph(build());
  assert(renderer.framePosition() == 24000);
  renderer.renderNextFrame(frame);
  assert(frame[0][0] == 0.75f && frame[1][0] == 1);
  renderer.reset();
  assert(renderer.framePosition() == 0);
}

int main() {
  stepClockDoesNotAccumulateRoundingError();
  padsRetriggerAndTracksRemainSeparate();
  rangeValidationAndModeAreExplicit();
  editingKeepsTheCurrentMusicalPositionAndVoice();
  std::cout << "sequencer: fractional timing, 8-bar wrap, stereo energy, pad retrigger, track routing, clip window, ranges passed\n";
}
