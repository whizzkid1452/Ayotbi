#include "stereo-mixer.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace ayotbi;
void require(bool condition, const char *message) {
  if (!condition) throw std::runtime_error(message);
}
int main() {
  try {
    StereoMixer mixer;
    StereoMixer::TrackFrame frames{};
    StereoMixer::Settings settings;
    frames[0] = {1, 0.5};
    require(mixer.processFrame(frames, settings) == StereoMixer::StereoFrame{1, 0.5}, "unity centre");
    settings[0].gain = 0.5;
    settings[0].pan = -1;
    require(mixer.processFrame(frames, settings) == StereoMixer::StereoFrame{0.5, 0}, "left gain/balance");
    settings[0].pan = 1;
    require(mixer.processFrame(frames, settings) == StereoMixer::StereoFrame{0, 0.25}, "right balance");
    settings[0] = {};
    frames[7] = {0.25, 0.25};
    settings[7].solo = true;
    require(mixer.processFrame(frames, settings) == StereoMixer::StereoFrame{0.25, 0.25}, "solo excludes others");
    settings[0].solo = true;
    require(mixer.processFrame(frames, settings) == StereoMixer::StereoFrame{1.25, 0.75}, "multiple solo sum");
    settings[0].muted = true;
    require(mixer.processFrame(frames, settings) == StereoMixer::StereoFrame{0.25, 0.25}, "mute wins over solo");
    settings = {};
    frames = {};
    std::array<int, mixerTrackCount> latencies{};
    latencies[0] = 3;
    require(mixer.setLatencies(latencies), "valid latency");
    require(mixer.latencyFrames() == 3 && mixer.compensationFrames(7) == 3, "parallel compensation");
    // Track 0's processor delays its impulse by 3; track 7 is dry.
    for (int frame = 0; frame < 7; ++frame) {
      frames = {};
      if (frame == 0) frames[7] = {1, 1};
      if (frame == 3) frames[0] = {1, 1};
      const auto output = mixer.processFrame(frames, settings);
      require(output == StereoMixer::StereoFrame{frame == 3 ? 2.0f : 0.0f, frame == 3 ? 2.0f : 0.0f}, "impulses align sample-exact");
    }
    frames = {};
    frames[7] = {1, 1};
    mixer.processFrame(frames, settings);
    mixer.reset();
    frames = {};
    for (int frame = 0; frame < 4; ++frame)
      require(mixer.processFrame(frames, settings) == StereoMixer::StereoFrame{}, "reset clears delayed sound");
    latencies[3] = maximumCompensationFrames + 1;
    require(!mixer.setLatencies(latencies) && mixer.latencyFrames() == 3, "reject oversized latency atomically");
    latencies[3] = -1;
    require(!mixer.setLatencies(latencies), "negative latency");
    latencies = {};
    require(mixer.setLatencies(latencies) && mixer.latencyFrames() == 0, "bypassed latency reset");
    std::cout << "stereo-mixer: gain/balance/mute/solo/latency/reset/bounds passed\n";
    return 0;
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
