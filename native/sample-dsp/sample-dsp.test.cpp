#include "sample-dsp.h"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace ayotbi;
namespace {
void require(bool condition, const char *message) {
  if (!condition)
    throw std::runtime_error(message);
}
double frequency(const std::vector<float> &channel) {
  // Count positive zero crossings in the steady middle, excluding padded edges.
  const auto start = static_cast<int>(channel.size() / 4);
  const auto end = static_cast<int>(channel.size() * 3 / 4);
  int crossings = 0;
  double energy = 0;
  for (int frame = start + 1; frame < end; ++frame) {
    if (channel[frame - 1] <= 0 && channel[frame] > 0)
      ++crossings;
    energy += channel[frame] * channel[frame];
  }
  require(energy / (end - start) > 0.001, "transform must not return silence");
  return crossings * 48000.0 / (end - start);
}
} // namespace

int main() {
  try {
    const SampleChannels source{{1, 0.75f, 0.5f, 0.25f, 0}, {0, 0.25f, 0.5f, 0.75f, 1}};
    auto edits = SampleEdits{.startFrame = 1, .endFrame = 4, .gain = 0.5, .reversed = true};
    const auto result = renderSample(source, edits);
    require(result.error.empty(), "trim/reverse/gain should succeed");
    require(result.channels == SampleChannels{{0.125f, 0.25f, 0.375f}, {0.375f, 0.25f, 0.125f}},
            "exclusive trim, reversal and stereo gain must be exact");
    require(source[0][1] == 0.75f, "source must be untouched");
    edits = SampleEdits{.endFrame = 5, .fadeInFrames = 2, .fadeOutFrames = 2};
    auto faded = renderSample(SampleChannels{{1, 1, 1, 1, 1}}, edits);
    require(faded.channels[0] == std::vector<float>({0, 1, 1, 1, 0}), "fade endpoints");
    edits.fadeInFrames = 1;
    require(renderSample(source, edits).channels[0][0] == 0, "one-frame fade");

    for (auto invalid : {SampleEdits{.endFrame = 6}, SampleEdits{.startFrame = 2, .endFrame = 2},
                         SampleEdits{.endFrame = 5, .gain = 1.1},
                         SampleEdits{.endFrame = 5, .pitchSemitones = 25},
                         SampleEdits{.endFrame = 5, .timeStretch = 0.4},
                         SampleEdits{.endFrame = 5, .fadeInFrames = 4, .fadeOutFrames = 2},
                         SampleEdits{.endFrame = 5, .gain = std::numeric_limits<double>::quiet_NaN()}})
      require(!renderSample(source, invalid).error.empty(), "invalid edit must reject");
    require(!renderSample({{1}, {}}, SampleEdits{.endFrame = 1}).error.empty(), "channel lengths");
    require(!renderSample({{std::numeric_limits<float>::infinity()}}, SampleEdits{.endFrame = 1})
                 .error.empty(),
            "non-finite input");
    auto single = renderSample({{0.5f}}, SampleEdits{.endFrame = 1});
    require(single.channels[0][0] == 0.5f, "single-frame original should remain exact");
    require(renderSample({{0.5f}}, SampleEdits{.endFrame = 1, .timeStretch = 2}).channels[0].size() == 2,
            "short transforms must remain bounded and produce requested length");

    SampleChannels sine(2, std::vector<float>(48000));
    for (int frame = 0; frame < 48000; ++frame) {
      sine[0][frame] = 0.3f * std::sin(frame * 2 * 3.141592653589793 * 440 / 48000);
      sine[1][frame] = sine[0][frame] * 0.5f;
    }
    for (double stretch : {0.5, 1.0, 1.5, 2.0}) {
      auto stretched = renderSample(sine, SampleEdits{.endFrame = 48000, .timeStretch = stretch});
      require(stretched.error.empty(), "stretch must succeed");
      require(stretched.channels[0].size() == static_cast<size_t>(48000 * stretch), "exact length");
      require(std::abs(frequency(stretched.channels[0]) - 440) < 10, "time stretch preserves pitch");
    }
    for (double semitones : {-24.0, -12.0, 12.0, 24.0}) {
      auto shifted = renderSample(sine, SampleEdits{.endFrame = 48000, .pitchSemitones = semitones});
      require(shifted.error.empty() && shifted.channels[0].size() == 48000, "pitch preserves length");
      const auto expected = 440 * std::pow(2.0, semitones / 12);
      require(std::abs(frequency(shifted.channels[0]) - expected) < 10, "pitch frequency");
    }
    SampleChannels shortTone{{sine[0].begin(), sine[0].begin() + 960}};
    auto shortShift = renderSample(shortTone, SampleEdits{.endFrame = 960, .pitchSemitones = 12,
                                                        .timeStretch = 1.5});
    double shortEnergy = 0;
    for (auto value : shortShift.channels[0])
      shortEnergy += value * value;
    require(shortEnergy > 0.001, "20ms one-shot transform must remain audible");
    require(renderSample({{0.5f}}, SampleEdits{.endFrame = 1, .timeStretch = 0.5}).channels[0].size() == 1,
            "half-speed one-frame rounding matches the protocol");
    auto combined = renderSample(sine, SampleEdits{.endFrame = 48000, .pitchSemitones = 12,
                                                   .timeStretch = 1.5});
    require(combined.channels[0].size() == 72000 &&
                std::abs(frequency(combined.channels[0]) - 880) < 10,
            "independent simultaneous pitch and time");
    std::cout << "sample-dsp: trim/reverse/gain/fades/bounds/short/stereo/pitch/stretch passed\n";
    return 0;
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
