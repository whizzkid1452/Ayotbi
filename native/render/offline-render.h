#pragma once
#include "offline-source.h"
#include <atomic>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <optional>
#include <memory>

namespace ayotbi {
struct OfflineRenderInput {
  juce::AudioBuffer<float> samples;
  std::shared_ptr<OfflineSource> source;
  std::optional<juce::PluginDescription> pluginDescription;
  juce::MemoryBlock pluginState;
  float outputGain = 1.0f;
  bool bypassed = false;
};

struct OfflineRenderResult {
  bool succeeded = false;
  juce::String message;
  juce::int64 frames = 0, clippedSamples = 0;
  double peak = 0;
  bool tailTruncated = false;
};

// Prepare and destroy on the message thread. Only render() runs on the worker.
// The isolated processor never shares its delay lines or parameters with playback.
class OfflineRenderJob {
public:
  OfflineRenderJob(OfflineRenderInput input, std::unique_ptr<juce::AudioProcessor> processor);
  ~OfflineRenderJob();
  juce::String prepare();
  OfflineRenderResult render(const juce::File &destination);
  void cancel() { cancelled.store(true); }

private:
  OfflineRenderInput input;
  std::unique_ptr<juce::AudioProcessor> processor;
  std::atomic<bool> cancelled{false};
  int latency = 0, tailFrames = 0;
  bool prepared = false, tailTruncated = false;
};

std::shared_ptr<OfflineRenderJob> prepareOfflineRender(OfflineRenderInput input,
                                                    juce::String &error);
} // namespace ayotbi
