#pragma once
#include <juce_audio_basics/juce_audio_basics.h>

namespace ayotbi {
// A fixed musical source with isolated processors, prepared on the message thread.
class OfflineSource {
public:
  virtual ~OfflineSource() = default;
  virtual juce::int64 lengthFrames() const = 0;
  virtual int latencyFrames() const { return 0; }
  virtual double tailSeconds() const { return 0; }
  virtual bool hasEffects() const { return false; }
  // Continues processing silence after lengthFrames() to flush latency and tails.
  virtual juce::String renderNext(juce::AudioBuffer<float> &output, int frames) = 0;
};
} // namespace ayotbi
