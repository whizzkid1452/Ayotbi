#include "stereo-mixer.h"
#include <algorithm>

namespace ayotbi {
bool StereoMixer::setLatencies(const std::array<int, mixerTrackCount> &latencies) {
  for (const auto latency : latencies)
    if (latency < 0 || latency > maximumCompensationFrames)
      return false;
  if (latencies == previousLatencies)
    return true;
  previousLatencies = latencies;
  maximumLatency = *std::max_element(latencies.begin(), latencies.end());
  for (int track = 0; track < mixerTrackCount; ++track) {
    delays[track] = maximumLatency - latencies[track];
    history[track].assign(delays[track], StereoFrame{});
    positions[track] = 0;
  }
  return true;
}

void StereoMixer::reset() {
  positions = {};
  for (auto &track : history)
    std::fill(track.begin(), track.end(), StereoFrame{});
}

StereoMixer::StereoFrame StereoMixer::processFrame(const TrackFrame &inputs, const Settings &settings) {
  const bool anySolo = std::any_of(settings.begin(), settings.end(), [](const TrackMix &track) { return track.solo; });
  StereoFrame output{};
  for (int track = 0; track < mixerTrackCount; ++track) {
    auto delayed = inputs[track];
    if (delays[track] > 0) {
      const auto position = positions[track];
      delayed = history[track][position];
      history[track][position] = inputs[track];
      positions[track] = (position + 1) % delays[track];
    }
    const auto &mix = settings[track];
    if (mix.muted || (anySolo && !mix.solo))
      continue;
    // Stereo balance: centre preserves both original channels at unity gain.
    output[0] += delayed[0] * mix.gain * (mix.pan > 0 ? 1 - mix.pan : 1);
    output[1] += delayed[1] * mix.gain * (mix.pan < 0 ? 1 + mix.pan : 1);
  }
  return output;
}
} // namespace ayotbi
