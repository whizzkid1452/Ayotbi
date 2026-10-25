#pragma once
#include "worker-process.h"
#include <juce_audio_processors/juce_audio_processors.h>

namespace ayotbi {
class HostedPlugin final : public juce::AudioPluginInstance, private juce::Timer {
public:
  HostedPlugin(std::unique_ptr<host::WorkerProcess>, const juce::var &metadata, juce::String &error);
  ~HostedPlugin() override;
  const juce::String getName() const override { return description.name; }
  void fillInPluginDescription(juce::PluginDescription &value) const override { value = description; }
  void prepareToPlay(double rate, int block) override;
  void releaseResources() override { ready = false; }
  void reset() override;
  void processBlock(juce::AudioBuffer<float> &, juce::MidiBuffer &) override;
  bool acceptsMidi() const override { return false; }
  bool producesMidi() const override { return false; }
  bool isMidiEffect() const override { return false; }
  double getTailLengthSeconds() const override { return tail; }
  juce::AudioProcessorEditor *createEditor() override { return nullptr; }
  bool hasEditor() const override { return editorAvailable; }
  int getNumPrograms() override { return 1; }
  int getCurrentProgram() override { return 0; }
  void setCurrentProgram(int) override {}
  const juce::String getProgramName(int) override { return {}; }
  void changeProgramName(int, const juce::String &) override {}
  void getStateInformation(juce::MemoryBlock &) override;
  void setStateInformation(const void *, int) override;
  bool isBusesLayoutSupported(const BusesLayout &layout) const override;
  bool failed() const noexcept;
  juce::String error() const;
  bool flush();
  void openRemoteEditor();
  void closeRemoteEditor();
  int workerPid() const { return worker->processId(); }
  std::uint32_t processedBlocks() const { return shared->processedAudioBlocks.load(); }
  std::uint32_t changedBlocks() const { return shared->changedAudioBlocks.load(); }
private:
  class Parameter;
  bool readMetadata(const juce::var &, bool constructing);
  void timerCallback() override;
  void resetQueues(int delayFrames);
  bool collect();
  void failure(host::Fault) noexcept;
  std::unique_ptr<host::WorkerProcess> worker;
  host::SharedAudio *shared = nullptr;
  juce::PluginDescription description;
  juce::MemoryBlock lastState;
  std::vector<Parameter *> parameters;
  std::uint32_t changes = 0, writeIndex = 0, readIndex = 0;
  static constexpr int fifoFrames = host::maximumFrames * (host::ringSize + 2);
  std::array<std::array<float, fifoFrames>, 2> fifo{};
  int fifoRead = 0, fifoWrite = 0, fifoCount = 0, configuredBlock = 0;
  bool ready = false, editorAvailable = false;
  double tail = 0;
};

std::unique_ptr<juce::AudioPluginInstance> createHostedPlugin(const juce::File &, double rate, int block, bool offline, juce::String &error);
std::unique_ptr<juce::AudioPluginInstance> createHostedPlugin(const juce::PluginDescription &, double rate, int block, bool offline, juce::String &error);
#ifdef AYOTBI_HOST_TESTS
std::unique_ptr<HostedPlugin> createTestHostedPlugin(const juce::String &mode, bool offline, juce::String &error);
#endif
bool hostedPluginFailed(const juce::AudioProcessor *) noexcept;
juce::String hostedPluginError(const juce::AudioProcessor *);
bool flushHostedPlugin(juce::AudioProcessor *);
} // namespace ayotbi
