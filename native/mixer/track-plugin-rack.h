#pragma once
#include "stereo-mixer.h"
#include <atomic>
#include <juce_audio_processors/juce_audio_processors.h>


namespace ayotbi {
bool validMixerOperation(const juce::var &operation);

// Owns only track processing. Sources, transport and the legacy master remain outside.
class TrackPluginRack final {
public:
  TrackPluginRack();
  ~TrackPluginRack();
  void prepare(double rate, int blockSize, bool nonRealtime = false);
  juce::String load(int track, const juce::File &file, int reservedMasterSlots);
  juce::String edit(const juce::var &operation);
  void openEditor(int track);
  void closeEditor(int track);
  void remove(int track);
  juce::var snapshot(int reservedMasterSlots) const;
  juce::var persistentState() const;
  juce::String restore(const juce::var &state, int reservedMasterSlots);
  unsigned consumeChanges() { return changed.exchange(0); }
  bool refreshLatency();
  void reset() { mixer.reset(); }
  void resetHostQueues();
  void process(std::array<juce::AudioBuffer<float>, mixerTrackCount> &tracks,
               juce::AudioBuffer<float> &output, int frames);
  int pluginCount() const;
  int latencyFrames() const { return mixer.latencyFrames(); }
  double tailSeconds() const;
  bool hasActivePlugins() const;
  bool latenciesMatch() const;
  juce::String error() const { const auto fault = hostError(); return fault.isNotEmpty() ? fault : lastError; }
  bool hostFailed() const noexcept;
  juce::String hostError() const;

private:
  struct Listener final : juce::AudioProcessorListener {
    Listener(std::atomic<unsigned> &changed, int track) : changed(changed), bit(1u << track) {}
    void audioProcessorParameterChanged(juce::AudioProcessor *, int, float) override { changed.fetch_or(bit); }
    void audioProcessorChanged(juce::AudioProcessor *, const ChangeDetails &) override { changed.fetch_or(bit); }
    std::atomic<unsigned> &changed;
    unsigned bit;
  };
  struct Slot {
    std::unique_ptr<juce::AudioPluginInstance> plugin;
    std::unique_ptr<juce::DocumentWindow> editor;
    std::unique_ptr<Listener> listener;
    juce::File file;
    bool bypassed = false;
  };
  unsigned latencyChanges() const;
  std::unique_ptr<juce::AudioPluginInstance> create(const juce::File &file, juce::String &error);
  void assign(int track, std::unique_ptr<juce::AudioPluginInstance> plugin, const juce::File &file);
  std::array<Slot, mixerTrackCount> slots;
  StereoMixer::Settings settings;
  StereoMixer mixer;
  std::atomic<unsigned> changed{0};
  juce::MidiBuffer midi;
  double sampleRate = 48000;
  int blockSize = 256;
  bool nonRealtime = false;
  juce::String lastError;
};
} // namespace ayotbi
