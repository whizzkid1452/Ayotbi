#pragma once
#include "offline-source.h"
#include "../mixer/track-plugin-rack.h"
#include "../sequencer/sequence-renderer.h"

namespace ayotbi {
class TrackRenderSource final : public OfflineSource {
public:
  TrackRenderSource(std::unique_ptr<PreparedSequence> graph, juce::AudioBuffer<float> preview,
                    std::unique_ptr<TrackPluginRack> rack);
  juce::int64 lengthFrames() const override { return sourceFrames; }
  int latencyFrames() const override { return rack->latencyFrames(); }
  double tailSeconds() const override { return rack->tailSeconds(); }
  bool hasEffects() const override { return rack->hasActivePlugins(); }
  juce::String renderNext(juce::AudioBuffer<float> &output, int frames) override;

private:
  std::unique_ptr<TrackPluginRack> rack;
  SequenceRenderer sequence;
  juce::AudioBuffer<float> preview, mixed;
  std::array<juce::AudioBuffer<float>, mixerTrackCount> tracks;
  juce::int64 sourceFrames = 0, cursor = 0;
  bool useSequence = false;
};
} // namespace ayotbi
