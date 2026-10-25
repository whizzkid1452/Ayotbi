#pragma once
#include "../sample-dsp/sample-dsp.h"
#include <atomic>
#include "../render/offline-render.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include "../sequencer/sequence-document.h"
#include <functional>
#include <map>

namespace ayotbi {
struct PreparedSample {
  juce::File file;
  SampleChannels original;
  SampleEdits edits;
  juce::AudioBuffer<float> samples;
  juce::var waveform;
  juce::String error;
};
class AudioEngine final : public juce::AudioSource {
public:
  AudioEngine();
  ~AudioEngine() override;
  juce::String startDevice(const juce::String &outputDevice = {});
  juce::String loadSample(const juce::File &file);
  juce::String setSampleEdits(const juce::var &value);
  SampleChannels copyOriginalSamples() const { return originalSamples; }
  void applySampleRender(SampleRenderResult result, const SampleEdits &edits);
  juce::String loadPlugin(const juce::File &file);
  using AssetResolver = std::function<juce::File(const juce::String &, juce::String &)>;
  void setAssetResolver(AssetResolver resolver) { assetResolver = std::move(resolver); }
  juce::String editSequence(const juce::var &operation);
  std::unique_ptr<PreparedSequence> prepareSequenceRenderGraph(juce::String &error);
  void prepareToPlay(int samplesPerBlockExpected, double sampleRate) override;
  void releaseResources() override;
  void getNextAudioBlock(const juce::AudioSourceChannelInfo &block) override;
  juce::var snapshot() const;
  juce::var persistentState() const;
  juce::String restore(const juce::var &state);
  bool needsSamplePreparation(const juce::var &state) const;
  static PreparedSample prepareSampleState(const juce::var &state);
  juce::String restorePreparedState(const juce::var &state, PreparedSample prepared);
  bool setParameter(int index, float value);
  void openEditor();
  void setPlaying(bool value) {
    if (!value) sequenceReset.store(true);
    playing.store(value);
  }
  bool isPlaying() const {
    return playing.load();
  }
  bool hasSample() const { return samples.getNumSamples() > 0; }
  bool isSequenceEnabled() const { return sequence.enabled(); }
  bool hasPlayableContent() const {
    return sequence.enabled() ? sequence.hasContent() : hasSample();
  }
  void setGain(float value) {
    gain.store(value);
  }
  void setBypassed(bool value) {
    bypassed.store(value);
  }
  bool consumePluginChange() {
    return pluginChanged.exchange(false);
  }
  OfflineRenderInput captureOfflineRender();
  juce::var verifyPlugin(const juce::File &file);

private:
  class PluginListener final : public juce::AudioProcessorListener {
  public:
    explicit PluginListener(std::atomic<bool> &changed) : dirty(changed) {}
    void audioProcessorParameterChanged(juce::AudioProcessor *, int, float) override {
      dirty.store(true);
    }
    void audioProcessorChanged(juce::AudioProcessor *, const ChangeDetails &) override {
      dirty.store(true);
    }

  private:
    std::atomic<bool> &dirty;
  };
  juce::String restoreNonSampleState(const juce::var &state);
  void applyPreparedSample(PreparedSample prepared);
  void detachDevice();
  void attachDevice();
  juce::String prepareSequence(const SequenceDocument &document);
  std::unique_ptr<PreparedSequence> prepareSequenceGraph(const SequenceDocument &document, juce::String &error);
  juce::AudioDeviceManager devices;
  juce::AudioSourcePlayer player;
  juce::AudioFormatManager formats;
  juce::AudioPluginFormatManager pluginFormats;
  juce::AudioBuffer<float> samples;
  SampleChannels originalSamples;
  SampleEdits sampleEdits;
  juce::File sampleFile, pluginFile;
  juce::var waveform;
  std::unique_ptr<juce::AudioPluginInstance> plugin;
  std::unique_ptr<juce::DocumentWindow> editorWindow;
  std::atomic<bool> playing{false}, bypassed{false}, pluginChanged{false};
  std::atomic<float> gain{0.2f};
  PluginListener listener{pluginChanged};
  int position = 0, blockSize = 256;
  double deviceRate = 48000;
  bool deviceAttached = false;
  AssetResolver assetResolver;
  SequenceRenderer sequence;
  std::map<std::string, std::weak_ptr<const SequenceSample>> sequenceSamples;
  std::atomic<bool> sequenceReset{false};
  std::atomic<int> sequenceStep{0};
};
bool readSampleEdits(const juce::var &value, SampleEdits &edits);
juce::var object(std::initializer_list<std::pair<juce::String, juce::var>> properties);
} // namespace ayotbi
