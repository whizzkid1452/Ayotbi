#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace ayotbi {
struct SampleEdits {
  int startFrame = 0;
  int endFrame = 0; // Exclusive, relative to the original WAV.
  double gain = 1;
  bool reversed = false;
  double pitchSemitones = 0;
  double timeStretch = 1;
  int fadeInFrames = 0; // Relative to the rendered output at 48 kHz.
  int fadeOutFrames = 0;
  bool operator==(const SampleEdits &) const = default;
};

using SampleChannels = std::vector<std::vector<float>>;
struct SampleRenderResult {
  SampleChannels channels;
  std::string error;
};

int renderedSampleFrames(const SampleEdits &edits);
std::string validateSampleEdits(const SampleEdits &edits, int originalFrames);
// Runs outside the audio callback. The source is never modified.
SampleRenderResult renderSample(const SampleChannels &source, const SampleEdits &edits);
} // namespace ayotbi
