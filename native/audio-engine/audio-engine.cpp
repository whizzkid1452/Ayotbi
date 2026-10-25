#include "audio-engine.h"
#include <cmath>

namespace ayotbi {
juce::var object(std::initializer_list<std::pair<juce::String, juce::var>> properties) {
  auto *value = new juce::DynamicObject();
  for (const auto &[key, entry] : properties)
    value->setProperty(key, entry);
  return juce::var(value);
}

AudioEngine::AudioEngine() {
  formats.registerBasicFormats();
  juce::addDefaultFormatsToManager(pluginFormats);
  waveform = juce::Array<juce::var>();
}

AudioEngine::~AudioEngine() {
  detachDevice();
  editorWindow.reset();
  if (plugin)
    plugin->removeListener(&listener);
  player.setSource(nullptr);
}

juce::String AudioEngine::startDevice(const juce::String &outputDevice) {
  juce::AudioDeviceManager::AudioDeviceSetup preferred;
  preferred.outputDeviceName = outputDevice;
  preferred.sampleRate = 48000;
  preferred.bufferSize = 256;
  auto error = devices.initialise(0, 2, nullptr, outputDevice.isEmpty(), {},
                                  outputDevice.isEmpty() ? nullptr : &preferred);
  if (error.isNotEmpty())
    return error;
  auto setup = devices.getAudioDeviceSetup();
  setup.sampleRate = 48000;
  setup.bufferSize = 256;
  error = devices.setAudioDeviceSetup(setup, true);
  if (error.isNotEmpty())
    return error;
  player.setSource(this);
  attachDevice();
  return {};
}

void AudioEngine::detachDevice() {
  if (deviceAttached)
    devices.removeAudioCallback(&player);
  deviceAttached = false;
}

void AudioEngine::attachDevice() {
  if (!devices.getCurrentAudioDevice())
    return;
  devices.addAudioCallback(&player);
  deviceAttached = true;
}

void AudioEngine::prepareToPlay(int count, double rate) {
  blockSize = count;
  deviceRate = rate;
  if (plugin)
    plugin->prepareToPlay(rate, count);
}

void AudioEngine::releaseResources() {
  if (plugin)
    plugin->releaseResources();
}

juce::String AudioEngine::loadSample(const juce::File &file) {
  if (file.getSize() > 64 * 1024 * 1024 || !file.hasFileExtension("wav"))
    return juce::String::fromUTF8("Phase 0에서는 64MB 이하 WAV를 선택해 주세요.");
  std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
  if (!reader || reader->sampleRate != 48000 || reader->numChannels > 2 ||
      reader->lengthInSamples <= 0 || reader->lengthInSamples > 48000 * 120)
    return juce::String::fromUTF8("48kHz, 모노 또는 스테레오, 120초 이하 WAV가 필요합니다.");
  juce::AudioBuffer<float> next(2, static_cast<int>(reader->lengthInSamples));
  if (!reader->read(&next, 0, next.getNumSamples(), 0, true, true))
    return juce::String::fromUTF8("WAV를 읽지 못했습니다.");
  if (reader->numChannels == 1)
    next.copyFrom(1, 0, next, 0, 0, next.getNumSamples());
  juce::Array<juce::var> peaks;
  for (int index = 0; index < 128; ++index) {
    const auto start = index * next.getNumSamples() / 128;
    const auto end = std::max(start + 1, (index + 1) * next.getNumSamples() / 128);
    peaks.add(juce::jlimit(0.0f, 1.0f, next.getMagnitude(0, start, end - start)));
  }
  detachDevice();
  playing.store(false);
  samples = std::move(next);
  position = 0;
  sampleFile = file;
  waveform = peaks;
  attachDevice();
  return {};
}

juce::String AudioEngine::loadPlugin(const juce::File &file) {
  if (!file.isDirectory() || !file.hasFileExtension("vst3"))
    return juce::String::fromUTF8("VST3 번들을 선택해 주세요.");
  juce::OwnedArray<juce::PluginDescription> descriptions;
  for (auto *format : pluginFormats.getFormats())
    if (format->getName() == "VST3")
      format->findAllTypesForFile(descriptions, file.getFullPathName());
  if (descriptions.isEmpty())
    return juce::String::fromUTF8("사용할 수 있는 VST3를 찾지 못했습니다.");
  juce::String error;
  auto next = pluginFormats.createPluginInstance(*descriptions[0], deviceRate, blockSize, error);
  if (!next)
    return juce::String::fromUTF8("플러그인 로딩 실패: ") + error;
  auto layout = next->getBusesLayout();
  if (layout.inputBuses.isEmpty() || layout.outputBuses.isEmpty())
    return juce::String::fromUTF8("스테레오 오디오 이펙트가 필요합니다.");
  layout.inputBuses.set(0, juce::AudioChannelSet::stereo());
  layout.outputBuses.set(0, juce::AudioChannelSet::stereo());
  if (!next->setBusesLayout(layout) || next->getTotalNumInputChannels() != 2 ||
      next->getTotalNumOutputChannels() != 2)
    return juce::String::fromUTF8("Phase 0은 스테레오 입출력 이펙트만 지원합니다.");
  detachDevice();
  editorWindow.reset();
  if (plugin)
    plugin->removeListener(&listener);
  plugin = std::move(next);
  pluginFile = file;
  plugin->setRateAndBufferSizeDetails(deviceRate, blockSize);
  plugin->prepareToPlay(deviceRate, blockSize);
  plugin->addListener(&listener);
  bypassed.store(false);
  pluginChanged.store(false);
  attachDevice();
  return {};
}

bool AudioEngine::setParameter(int index, float value) {
  if (!plugin || index < 0 || index >= plugin->getParameters().size())
    return false;
  auto *parameter = plugin->getParameters()[index];
  parameter->beginChangeGesture();
  parameter->setValueNotifyingHost(value);
  parameter->endChangeGesture();
  pluginChanged.store(false);
  return true;
}

void AudioEngine::getNextAudioBlock(const juce::AudioSourceChannelInfo &block) {
  block.clearActiveBufferRegion();
  if (!playing.load() || samples.getNumSamples() == 0)
    return;
  for (int frame = 0; frame < block.numSamples; ++frame) {
    for (int channel = 0; channel < std::min(2, block.buffer->getNumChannels()); ++channel)
      block.buffer->setSample(channel, block.startSample + frame,
                              samples.getSample(channel, position));
    position = (position + 1) % samples.getNumSamples();
  }
  if (plugin && !bypassed.load()) {
    // AudioSourcePlayer의 블록은 시작 오프셋이 0인 스테레오 버퍼다.
    juce::MidiBuffer midi;
    const juce::ScopedLock callbackLock(plugin->getCallbackLock());
    plugin->processBlock(*block.buffer, midi);
  }
  block.buffer->applyGain(block.startSample, block.numSamples, gain.load());
}

juce::var AudioEngine::snapshot() const {
  juce::var sampleState, pluginState;
  if (hasSample())
    sampleState = object({{"name", sampleFile.getFileName()},
                          {"duration", samples.getNumSamples() / 48000.0},
                          {"waveform", waveform}});
  if (plugin) {
    juce::PluginDescription description;
    plugin->fillInPluginDescription(description);
    juce::Array<juce::var> parameters;
    for (int index = 0; index < plugin->getParameters().size(); ++index) {
      const auto *parameter = plugin->getParameters()[index];
      parameters.add(object(
          {{"index", index}, {"name", parameter->getName(80)}, {"value", parameter->getValue()}}));
    }
    pluginState = object({{"name", description.name},
                          {"manufacturer", description.manufacturerName},
                          {"version", description.version},
                          {"bypassed", bypassed.load()},
                          {"parameters", parameters}});
  }
  return object({{"playing", playing.load()},
                 {"outputGain", gain.load()},
                 {"sample", sampleState},
                 {"plugin", pluginState},
                 {"audioDevice", deviceAttached && devices.getCurrentAudioDevice()
                                     ? devices.getCurrentAudioDevice()->getName()
                                     : juce::String()}});
}

OfflineRenderInput AudioEngine::captureOfflineRender() {
  OfflineRenderInput input;
  input.samples.makeCopyOf(samples);
  input.outputGain = gain.load();
  input.bypassed = bypassed.load();
  if (plugin && !input.bypassed) {
    juce::PluginDescription description;
    plugin->fillInPluginDescription(description);
    input.pluginDescription = description;
    // Share the processor lock with processBlock while checkpointing. Detaching
    // the audio device would release/prepare the live effect and reset its tail.
    const juce::ScopedLock callbackLock(plugin->getCallbackLock());
    plugin->getStateInformation(input.pluginState);
  }
  return input;
}

juce::var AudioEngine::persistentState() const {
  juce::MemoryBlock state;
  if (plugin) {
    const juce::ScopedLock callbackLock(plugin->getCallbackLock());
    plugin->getStateInformation(state);
  }
  return object({{"samplePath", sampleFile.getFullPathName()},
                 {"pluginPath", pluginFile.getFullPathName()},
                 {"pluginState", state.toBase64Encoding()},
                 {"outputGain", gain.load()},
                 {"bypassed", bypassed.load()}});
}

juce::String AudioEngine::restore(const juce::var &state) {
  juce::String error;
  const auto samplePath = state.getProperty("samplePath", "").toString();
  const auto pluginPath = state.getProperty("pluginPath", "").toString();
  if (samplePath.isEmpty()) {
    detachDevice();
    playing.store(false);
    samples.setSize(0, 0);
    sampleFile = juce::File();
    position = 0;
    attachDevice();
  } else if (samplePath != sampleFile.getFullPathName())
    error = loadSample(juce::File(samplePath));
  if (pluginPath.isEmpty()) {
    detachDevice();
    editorWindow.reset();
    if (plugin)
      plugin->removeListener(&listener);
    plugin.reset();
    pluginFile = juce::File();
    attachDevice();
  }
  if (pluginPath.isNotEmpty() && pluginPath != pluginFile.getFullPathName()) {
    auto pluginError = loadPlugin(juce::File(pluginPath));
    if (pluginError.isNotEmpty())
      error = pluginError;
  }
  if (plugin && pluginPath == pluginFile.getFullPathName()) {
    juce::MemoryBlock restored;
    if (!restored.fromBase64Encoding(state.getProperty("pluginState", "").toString()))
      return juce::String::fromUTF8("플러그인 상태를 읽지 못했습니다.");
    detachDevice();
    plugin->setStateInformation(restored.getData(), static_cast<int>(restored.getSize()));
    attachDevice();
  }
  gain.store(juce::jlimit(0.0f, 1.0f, static_cast<float>(state.getProperty("outputGain", 0.2))));
  bypassed.store(static_cast<bool>(state.getProperty("bypassed", false)));
  pluginChanged.store(false);
  return error;
}

void AudioEngine::openEditor() {
  if (!plugin)
    return;
  if (editorWindow) {
    editorWindow->setVisible(true);
    editorWindow->toFront(true);
    return;
  }
  auto *editor = plugin->createEditorAndMakeActive();
  if (!editor)
    editor = new juce::GenericAudioProcessorEditor(*plugin);
  class PluginWindow final : public juce::DocumentWindow {
  public:
    explicit PluginWindow(juce::AudioProcessorEditor *content)
        : DocumentWindow("Ayotbi - Plugin", juce::Colours::darkgrey, closeButton) {
      setUsingNativeTitleBar(true);
      setContentOwned(content, true);
      centreWithSize(content->getWidth(), content->getHeight());
      setVisible(true);
    }
    void closeButtonPressed() override {
      setVisible(false);
    }
  };
  editorWindow = std::make_unique<PluginWindow>(editor);
}

juce::var AudioEngine::verifyPlugin(const juce::File &file) {
  auto error = loadPlugin(file);
  if (error.isNotEmpty())
    return object({{"ok", false}, {"error", error}});
  if (plugin->getParameters().isEmpty())
    return object({{"ok", false}, {"error", juce::String::fromUTF8("공개 파라미터가 없습니다.")}});
  juce::MemoryBlock saved;
  plugin->getStateInformation(saved);
  const auto previous = plugin->getParameters()[0]->getValue();
  const auto changed = previous < 0.5f ? 0.85f : 0.15f;
  juce::AudioBuffer<float> baseline(2, 256 * 100);
  juce::MidiBuffer midi;
  for (int block = 0; block < 100; ++block) {
    juce::AudioBuffer<float> signal(2, 256);
    for (int channel = 0; channel < 2; ++channel)
      for (int frame = 0; frame < 256; ++frame)
        signal.setSample(channel, frame,
                         0.1f * std::sin(static_cast<float>(block * 256 + frame) * 0.0576f));
    plugin->processBlock(signal, midi);
    for (int channel = 0; channel < 2; ++channel)
      baseline.copyFrom(channel, block * 256, signal, channel, 0, 256);
  }
  plugin->reset();
  setParameter(0, changed);
  const auto observed = plugin->getParameters()[0]->getValue();
  juce::AudioBuffer<float> signal(2, 256);
  double difference = 0, parameterDifference = 0;
  for (int block = 0; block < 100; ++block) {
    for (int channel = 0; channel < 2; ++channel)
      for (int frame = 0; frame < 256; ++frame)
        signal.setSample(channel, frame,
                         0.1f * std::sin(static_cast<float>(block * 256 + frame) * 0.0576f));
    juce::AudioBuffer<float> original(signal);
    plugin->processBlock(signal, midi);
    for (int frame = 0; frame < 256; ++frame) {
      difference += std::abs(signal.getSample(0, frame) - original.getSample(0, frame));
      parameterDifference +=
          std::abs(signal.getSample(0, frame) - baseline.getSample(0, block * 256 + frame));
    }
  }
  plugin->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
  const auto restored = plugin->getParameters()[0]->getValue();
  return object(
      {{"ok", std::isfinite(difference) && difference > 0.001 &&
                  std::isfinite(parameterDifference) && parameterDifference > 0.001 &&
                  std::abs(observed - previous) > 0.01f && std::abs(restored - previous) < 0.001f},
       {"plugin", plugin->getName()},
       {"initialParameter", previous},
       {"changedParameter", observed},
       {"restoredParameter", restored},
       {"absoluteAudioDifference", difference},
       {"parameterAudioDifference", parameterDifference}});
}
} // namespace ayotbi
