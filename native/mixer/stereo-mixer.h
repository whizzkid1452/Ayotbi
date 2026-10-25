#pragma once
#include <array>
#include <vector>

namespace ayotbi {
constexpr int mixerTrackCount = 8;
constexpr int maximumCompensationFrames = 48000 * 2;
struct TrackMix {
  float gain = 1, pan = 0;
  bool muted = false, solo = false;
};
class StereoMixer {
public:
  using StereoFrame = std::array<float, 2>;
  using TrackFrame = std::array<StereoFrame, mixerTrackCount>;
  using Settings = std::array<TrackMix, mixerTrackCount>;
  // Allocates only when the reported latency changes; call outside the callback.
  bool setLatencies(const std::array<int, mixerTrackCount> &latencies);
  void reset();
  StereoFrame processFrame(const TrackFrame &inputs, const Settings &settings);
  int latencyFrames() const { return maximumLatency; }
  int reportedLatency(int track) const { return previousLatencies[track]; }
  int compensationFrames(int track) const { return delays[track]; }

private:
  std::array<int, mixerTrackCount> previousLatencies{}, delays{}, positions{};
  std::array<std::vector<StereoFrame>, mixerTrackCount> history;
  int maximumLatency = 0;
};
} // namespace ayotbi
