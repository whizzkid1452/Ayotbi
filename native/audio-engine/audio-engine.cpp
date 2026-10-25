#include "../plugin-host/hosted-plugin.h"
#include "audio-engine.h"
#include "../render/track-render-source.h"
#include <cmath>
#include "plugin-state-validation.h"
#include <juce_cryptography/juce_cryptography.h>

namespace ayotbi {
juce::var object(std::initializer_list<std::pair<juce::String, juce::var>> properties) {
  auto *value = new juce::DynamicObject();
  for (const auto &[key, entry] : properties)
    value->setProperty(key, entry);
  return juce::var(value);
}

namespace {
juce::var samplePeaks(const juce::AudioBuffer<float> &buffer) {
  juce::Array<juce::var> peaks;
  const auto count = std::min(128, buffer.getNumSamples());
  for (int index = 0; index < count; ++index) {
    const auto start = index * buffer.getNumSamples() / count;
    const auto end = (index + 1) * buffer.getNumSamples() / count;
    peaks.add(juce::jlimit(0.0f, 1.0f, buffer.getMagnitude(start, end - start)));
  }
  return peaks;
}
} // namespace

AudioEngine::AudioEngine() {
  formats.registerBasicFormats();
  waveform = juce::Array<juce::var>();
  for (auto &buffer : trackBuffers) buffer.setSize(2, blockSize);
  mixedBuffer.setSize(2, blockSize);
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
  if (mutationDepth > 0 || !devices.getCurrentAudioDevice())
    return;
  devices.addAudioCallback(&player);
  deviceAttached = true;
}

void AudioEngine::prepareToPlay(int count, double rate) {
  blockSize = count;
  deviceRate = rate;
  for (auto &buffer : trackBuffers) buffer.setSize(2, count);
  mixedBuffer.setSize(2, count);
  trackRack.prepare(rate, count);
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
  SampleChannels originals(2);
  for (int channel = 0; channel < 2; ++channel) {
    const auto *data = next.getReadPointer(channel);
    originals[channel].assign(data, data + next.getNumSamples());
    if (!std::all_of(originals[channel].begin(), originals[channel].end(),
                     [](float value) { return std::isfinite(value); }))
      return juce::String::fromUTF8("WAV에 유한하지 않은 오디오 값이 있습니다.");
  }
  const auto peaks = samplePeaks(next);
  detachDevice();
  playing.store(false);
  originalSamples = std::move(originals);
  sampleEdits = SampleEdits{.endFrame = next.getNumSamples()};
  samples = std::move(next);
  position = 0;
  sampleFile = file;
  waveform = peaks;
  attachDevice();
  return {};
}

juce::String AudioEngine::setSampleEdits(const juce::var &value) {
  SampleEdits nextEdits;
  if (originalSamples.empty())
    return juce::String::fromUTF8("먼저 WAV를 선택해 주세요.");
  if (!readSampleEdits(value, nextEdits))
    return juce::String::fromUTF8("샘플 편집 값이 잘못됐습니다.");
  if (nextEdits == sampleEdits)
    return {};
  auto rendered = renderSample(originalSamples, nextEdits);
  if (!rendered.error.empty())
    return juce::String::fromUTF8(rendered.error.c_str());
  applySampleRender(std::move(rendered), nextEdits);
  return {};
}

void AudioEngine::applySampleRender(SampleRenderResult rendered, const SampleEdits &nextEdits) {
  juce::AudioBuffer<float> next(2, static_cast<int>(rendered.channels[0].size()));
  for (int channel = 0; channel < 2; ++channel)
    next.copyFrom(channel, 0, rendered.channels[channel].data(), next.getNumSamples());
  const auto peaks = samplePeaks(next);
  detachDevice();
  samples = std::move(next);
  sampleEdits = nextEdits;
  waveform = peaks;
  position = 0;
  attachDevice();
}

SequenceSampleCache AudioEngine::sequenceCacheSnapshot() const {
  SequenceSampleCache cache;
  for (const auto &[key, sample] : sequenceSamples)
    if (auto shared = sample.lock()) cache[key] = shared;
  return cache;
}

std::unique_ptr<PreparedSequence> AudioEngine::prepareSequenceState(const juce::var &state, AssetResolver resolver,
  juce::String &error, const SequenceSampleCache &cache) {
  SequenceDocument document;
  if (state.hasProperty("sequence") && !parseSequence(state["sequence"], document)) {
    error = juce::String::fromUTF8("저장한 패턴 형식이 잘못됐습니다.");
    return {};
  }
  return buildSequenceGraph(document, resolver, error, cache);
}

std::unique_ptr<PreparedSequence> AudioEngine::prepareSequenceGraph(const SequenceDocument &document, juce::String &error) {
  return buildSequenceGraph(document, assetResolver, error, sequenceCacheSnapshot());
}

std::unique_ptr<PreparedSequence> AudioEngine::prepareSequenceRenderGraph(juce::String &error) {
  error.clear();
  auto graph = sequence.copyGraph();
  if (!graph) error = juce::String::fromUTF8("먼저 재생할 패턴을 준비해 주세요.");
  return graph;
}

void AudioEngine::applyPreparedSequence(std::unique_ptr<PreparedSequence> graph) {
  if (!graph) return;
  std::map<std::string, std::weak_ptr<const SequenceSample>> nextCache;
  for (int index = 0; index < sequencePadCount; ++index) {
    const auto &pad = graph->document.pads[index];
    if (graph->pads[index]) nextCache[sequenceSampleCacheKey(pad.assetId, pad.edits)] = graph->pads[index];
  }
  for (size_t index = 0; index < graph->document.clips.size(); ++index) {
    const auto &clip = graph->document.clips[index];
    nextCache[sequenceSampleCacheKey(clip.assetId, clip.edits)] = graph->clips[index];
  }
  detachDevice();
  sequence.setGraph(std::move(graph));
  sequenceSamples = std::move(nextCache);
  sequenceStep.store(static_cast<int>(sequence.framePosition() * sequenceStepCount / sequence.loopLength()));
  attachDevice();
}

juce::String AudioEngine::prepareSequence(const SequenceDocument &document) {
  juce::String error;
  auto graph = prepareSequenceGraph(document, error);
  if (graph) applyPreparedSequence(std::move(graph));
  return error;
}

bool AudioEngine::needsSequencePreparation(const juce::var &state) const {
  SequenceDocument target;
  if (state.hasProperty("sequence") && !parseSequence(state["sequence"], target)) return true;
  return juce::JSON::toString(serializeSequence(sequence.document()), true) !=
         juce::JSON::toString(serializeSequence(target), true);
}

juce::var AudioEngine::sequenceEditState(const juce::var &operation, juce::String &error) const {
  auto document = sequence.document();
  const auto edited = ayotbi::editSequence(operation, document);
  if (edited.failed()) { error = edited.getErrorMessage(); return {}; }
  auto state = object({{"sequence", serializeSequence(document)}});
  error.clear();
  return state;
}

juce::String AudioEngine::editSequence(const juce::var &operation) {
  juce::String error;
  const auto target = sequenceEditState(operation, error);
  if (error.isNotEmpty()) return error;
  auto graph = prepareSequenceState(target, assetResolver, error, sequenceCacheSnapshot());
  if (graph) applyPreparedSequence(std::move(graph));
  return error;
}

IntentGuardResult AudioEngine::checkIntentOperation(const juce::var &operation, const IntentExecutionContext &context) const {
  const auto mixer = operation["type"].toString() == "mixer.setTrack" ? snapshot()["mixer"] : juce::var();
  return checkIntentLocks(intentLocks, intentTopology(sequence.document()), classifyIntentEffect(operation, mixer), context);
}

IntentGuardResult AudioEngine::checkIntentPluginChanges(std::uint32_t changedTrackMask) const {
  return ayotbi::checkIntentPluginChanges(intentLocks, intentTopology(sequence.document()), changedTrackMask);
}

juce::String AudioEngine::setIntentLock(const juce::var &operation, const IntentExecutionContext &context) {
  if (!validIntentLockOperation(operation)) return juce::String::fromUTF8("올바른 고정 변경이 필요합니다.");
  const auto permission = checkIntentOperation(operation, context);
  if (permission != IntentGuardResult::Allowed) return intentGuardMessage(permission);
  const auto target = intentTargetFromVar(operation["target"]);
  if (!intentTargetExists(intentTopology(sequence.document()), target)) return juce::String::fromUTF8("고정할 대상을 찾지 못했습니다.");
  const auto found = std::find(intentLocks.begin(), intentLocks.end(), target);
  if (static_cast<bool>(operation["locked"]) && found == intentLocks.end()) intentLocks.push_back(target);
  else if (!static_cast<bool>(operation["locked"]) && found != intentLocks.end()) intentLocks.erase(found);
  std::sort(intentLocks.begin(), intentLocks.end(), [](const auto &left, const auto &right) {
    return left.kind == right.kind ? left.id < right.id : left.kind < right.kind;
  });
  if (!intentLocks.empty()) {
    editorWindow.reset();
    for (int track = 0; track < mixerTrackCount; ++track)
      if (checkIntentPluginChanges(1u << track) != IntentGuardResult::Allowed) trackRack.closeEditor(track);
    // 창 종료로 바뀐 내부 상태까지 이 고정 체크포인트에 포함한다.
    pluginChanged.store(false);
  }
  return {};
}

juce::String AudioEngine::loadPlugin(const juce::File &file) {
  if (!plugin && trackRack.pluginCount() >= 4)
    return juce::String::fromUTF8("플러그인은 트랙과 마스터를 합쳐 최대 4개까지 사용할 수 있습니다.");
  if (!file.isDirectory() || !file.hasFileExtension("vst3"))
    return juce::String::fromUTF8("VST3 번들을 선택해 주세요.");
  juce::String error;
  auto next = createHostedPlugin(file, deviceRate, blockSize, false, error);
  if (!next) return juce::String::fromUTF8("별도 플러그인 호스트를 열지 못했습니다: ") + error;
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

juce::String AudioEngine::loadTrackPlugin(int track, const juce::File &file) {
  detachDevice();
  const auto error = trackRack.load(track, file, plugin ? 1 : 0);
  attachDevice();
  return error;
}

juce::String AudioEngine::editMixer(const juce::var &operation) {
  DeviceMutation mutation(*this);
  const auto previous = trackRack.persistentState();
  auto error = trackRack.edit(operation);
  if (error.isNotEmpty()) {
    const auto rollback = trackRack.restore(previous, plugin ? 1 : 0);
    if (rollback.isNotEmpty()) {
      playing.store(false);
      error += juce::String::fromUTF8(" 이전 믹서 복원도 실패해 재생을 중단했습니다.");
    }
  }
  if (trackRack.error().isNotEmpty()) playing.store(false);
  return error;
}

void AudioEngine::removeMasterPlugin() {
  detachDevice();
  editorWindow.reset();
  if (plugin) plugin->removeListener(&listener);
  plugin.reset();
  pluginFile = juce::File();
  bypassed.store(false);
  pluginChanged.store(false);
  attachDevice();
}

bool AudioEngine::consumePluginChange() {
  changedTracks = trackRack.consumeChanges();
  if (pluginChanged.exchange(false)) changedTracks |= 1u << 8;
  if (changedTracks == 0) return false;
  detachDevice();
  if (!trackRack.refreshLatency()) playing.store(false);
  attachDevice();
  return true;
}

std::unique_ptr<TrackPluginRack> AudioEngine::captureTrackRackForRender(juce::String &error) {
  auto rack = std::make_unique<TrackPluginRack>();
  rack->prepare(48000, 256, true);
  error = rack->restore(trackRack.persistentState(), plugin ? 1 : 0);
  if (error.isNotEmpty()) return {};
  return rack;
}

bool AudioEngine::setParameter(int index, float value) {
  DeviceMutation mutation(*this);
  if (!plugin || index < 0 || index >= plugin->getParameters().size())
    return false;
  auto *parameter = plugin->getParameters()[index];
  parameter->beginChangeGesture();
  parameter->setValueNotifyingHost(value);
  parameter->endChangeGesture();
  if (!flushHostedPlugin(plugin.get())) return false;
  pluginChanged.store(false);
  return true;
}

void AudioEngine::getNextAudioBlock(const juce::AudioSourceChannelInfo &block) {
  block.clearActiveBufferRegion();
  {
    const juce::ScopedLock lock(comparisonLock);
    if (comparisonAudio && comparisonAudio->getNumSamples() > 0) {
      for (int frame = 0; frame < block.numSamples; ++frame) {
        for (int channel = 0; channel < block.buffer->getNumChannels(); ++channel)
          block.buffer->setSample(channel, block.startSample + frame, comparisonAudio->getSample(std::min(channel, 1), comparisonPosition));
        comparisonPosition = (comparisonPosition + 1) % comparisonAudio->getNumSamples();
      }
      return;
    }
  }
  if (sequenceReset.exchange(false)) {
    sequence.reset();
    trackRack.reset();
    sequenceStep.store(0);
  }
  if (!playing.load() || !hasPlayableContent())
    return;
  for (int offset = 0; offset < block.numSamples; offset += blockSize) {
    const auto frames = std::min(blockSize, block.numSamples - offset);
    for (auto &buffer : trackBuffers) buffer.clear();
    SequenceRenderer::TrackFrame tracks;
    for (int frame = 0; frame < frames; ++frame) {
      if (sequence.enabled()) {
        sequence.renderNextFrame(tracks);
        for (int track = 0; track < mixerTrackCount; ++track)
          for (int channel = 0; channel < 2; ++channel)
            trackBuffers[track].setSample(channel, frame, tracks[track][channel]);
      } else {
        for (int channel = 0; channel < 2; ++channel)
          trackBuffers[0].setSample(channel, frame, samples.getSample(channel, position));
        position = (position + 1) % samples.getNumSamples();
      }
    }
    trackRack.process(trackBuffers, mixedBuffer, frames);
    for (int channel = 0; channel < std::min(2, block.buffer->getNumChannels()); ++channel)
      block.buffer->copyFrom(channel, block.startSample + offset, mixedBuffer, channel, 0, frames);
  }
  if (sequence.enabled())
    sequenceStep.store(static_cast<int>(sequence.framePosition() * sequenceStepCount / sequence.loopLength()));
  if (plugin && !bypassed.load()) {
    // AudioSourcePlayer의 블록은 시작 오프셋이 0인 스테레오 버퍼다.
    juce::MidiBuffer midi;
    plugin->processBlock(*block.buffer, midi);
  }
  if (hostFailed()) { playing.store(false); block.clearActiveBufferRegion(); return; }
  block.buffer->applyGain(block.startSample, block.numSamples, gain.load());
}

juce::var AudioEngine::snapshot() const {
  juce::var sampleState, pluginState;
  if (samples.getNumSamples() > 0)
    sampleState = object({{"name", sampleFile.getFileName()},
                          {"duration", samples.getNumSamples() / 48000.0},
                          {"originalFrames", static_cast<int>(originalSamples[0].size())},
                          {"edits", sampleEditsState(sampleEdits)},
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
  return object({{"pluginHostError", pluginHostError()}, {"locks", serializeIntentLocks(intentLocks)}, {"mixer", trackRack.snapshot(plugin ? 1 : 0)},
                 {"sequence", serializeSequence(sequence.document())},
                 {"sequenceStep", sequenceStep.load()},
                 {"playing", playing.load()},
                 {"outputGain", gain.load()},
                 {"sample", sampleState},
                 {"plugin", pluginState},
                 {"audioDevice", deviceAttached && devices.getCurrentAudioDevice()
                                     ? devices.getCurrentAudioDevice()->getName()
                                     : juce::String()}});
}

OfflineRenderInput AudioEngine::captureOfflineRender(const juce::var &candidateSteps) {
  if (hostFailed()) throw std::runtime_error("PLUGIN_HOST_FAILED");
  OfflineRenderInput input;
  input.outputGain = gain.load();
  input.bypassed = bypassed.load();
  juce::String error;
  std::unique_ptr<PreparedSequence> graph;
  juce::AudioBuffer<float> preview;
  if (sequence.enabled()) {
    graph = prepareSequenceRenderGraph(error);
    if (!graph) throw std::runtime_error(error.toStdString());
    if (const auto *operations = candidateSteps.getArray()) {
      for (const auto &operation : *operations) {
        if (operation["type"].toString() != "sequence.setStep" || !validSequenceOperation(operation))
          throw std::runtime_error("Invalid candidate step operation");
        graph->document.pads[static_cast<int>(operation["padIndex"])].steps[static_cast<int>(operation["step"])] = static_cast<float>(operation["velocity"]);
      }
      if (!prepareSequenceEvents(*graph)) throw std::runtime_error("Invalid candidate sequence");
    }
  } else
    preview.makeCopyOf(samples);
  if (plugin && !input.bypassed) {
    juce::PluginDescription description;
    plugin->fillInPluginDescription(description);
    input.pluginDescription = description;
    const juce::ScopedLock callbackLock(plugin->getCallbackLock());
    plugin->getStateInformation(input.pluginState);
  }
  // Capture all musical inputs before plugin construction can enter a nested message loop.
  auto rack = captureTrackRackForRender(error);
  if (!rack) throw std::runtime_error(error.toStdString());
  input.source = std::make_shared<TrackRenderSource>(std::move(graph), std::move(preview), std::move(rack));
  return input;
}

void AudioEngine::startComparison(std::shared_ptr<const juce::AudioBuffer<float>> audio) {
  std::shared_ptr<const juce::AudioBuffer<float>> previous;
  {
    const juce::ScopedLock lock(comparisonLock);
    previous = std::move(comparisonAudio);
    comparisonAudio = std::move(audio);
    comparisonPosition = 0;
  }
}
void AudioEngine::stopComparison() {
  std::shared_ptr<const juce::AudioBuffer<float>> previous;
  {
    const juce::ScopedLock lock(comparisonLock);
    previous = std::move(comparisonAudio);
    comparisonPosition = 0;
  }
}
bool AudioEngine::isComparing() const {
  const juce::ScopedLock lock(comparisonLock);
  return comparisonAudio != nullptr;
}

juce::var AudioEngine::persistentState() const {
  juce::MemoryBlock state;
  if (plugin) {
    const juce::ScopedLock callbackLock(plugin->getCallbackLock());
    plugin->getStateInformation(state);
  }
  return object({{"locks", serializeIntentLocks(intentLocks)}, {"mixer", trackRack.persistentState()},
                 {"sequence", serializeSequence(sequence.document())},
                 {"samplePath", sampleFile.getFullPathName()},
                 {"sampleEdits", !originalSamples.empty() ? sampleEditsState(sampleEdits) : juce::var()},
                 {"pluginPath", pluginFile.getFullPathName()},
                 {"pluginState", state.toBase64Encoding()},
                 {"outputGain", gain.load()},
                 {"bypassed", bypassed.load()}});
}

bool AudioEngine::needsSamplePreparation(const juce::var &state) const {
  const auto path = state["samplePath"].toString();
  if (path.isEmpty())
    return false;
  if (path != sampleFile.getFullPathName())
    return true;
  SampleEdits target;
  const auto value = state["sampleEdits"];
  if (value.isVoid())
    target = SampleEdits{.endFrame = static_cast<int>(originalSamples[0].size())};
  else if (!readSampleEdits(value, target))
    return true;
  return target != sampleEdits;
}

PreparedSample AudioEngine::prepareSampleState(const juce::var &state) {
  PreparedSample prepared;
  const auto path = state["samplePath"].toString();
  if (path.isEmpty())
    return prepared;
  prepared.file = juce::File(path);
  if (!prepared.file.hasFileExtension("wav") || prepared.file.getSize() > 64 * 1024 * 1024) {
    prepared.error = juce::String::fromUTF8("64MB 이하 WAV가 필요합니다.");
    return prepared;
  }
  const auto assetId = prepared.file.getFileNameWithoutExtension();
  if (assetId.length() == 64 && assetId.containsOnly("0123456789abcdef") &&
      juce::SHA256(prepared.file).toHexString() != assetId) {
    prepared.error = juce::String::fromUTF8("보관한 원본이 변경됐습니다. 기존 프로젝트를 보존하고 복구해 주세요.");
    return prepared;
  }
  juce::WavAudioFormat format;
  std::unique_ptr<juce::AudioFormatReader> reader(
      format.createReaderFor(prepared.file.createInputStream().release(), true));
  if (!reader || reader->sampleRate != 48000 || reader->numChannels < 1 ||
      reader->numChannels > 2 || reader->lengthInSamples <= 0 || reader->lengthInSamples > 48000 * 120) {
    prepared.error = juce::String::fromUTF8("48kHz, 모노 또는 스테레오, 120초 이하 WAV가 필요합니다.");
    return prepared;
  }
  juce::AudioBuffer<float> source(2, static_cast<int>(reader->lengthInSamples));
  if (!reader->read(&source, 0, source.getNumSamples(), 0, true, true)) {
    prepared.error = juce::String::fromUTF8("WAV를 읽지 못했습니다.");
    return prepared;
  }
  if (reader->numChannels == 1)
    source.copyFrom(1, 0, source, 0, 0, source.getNumSamples());
  prepared.edits = SampleEdits{.endFrame = source.getNumSamples()};
  if (!state["sampleEdits"].isVoid() && !readSampleEdits(state["sampleEdits"], prepared.edits)) {
    prepared.error = juce::String::fromUTF8("저장한 샘플 편집 값이 잘못됐습니다.");
    return prepared;
  }
  prepared.original.resize(2);
  for (int channel = 0; channel < 2; ++channel)
    prepared.original[channel].assign(source.getReadPointer(channel), source.getReadPointer(channel) + source.getNumSamples());
  source.setSize(0, 0);
  auto rendered = renderSample(prepared.original, prepared.edits);
  if (!rendered.error.empty()) {
    prepared.error = juce::String::fromUTF8(rendered.error.c_str());
    return prepared;
  }
  prepared.samples.setSize(2, static_cast<int>(rendered.channels[0].size()));
  for (int channel = 0; channel < 2; ++channel)
    prepared.samples.copyFrom(channel, 0, rendered.channels[channel].data(), prepared.samples.getNumSamples());
  prepared.waveform = samplePeaks(prepared.samples);
  return prepared;
}

void AudioEngine::applyPreparedSample(PreparedSample prepared) {
  detachDevice();
  samples = std::move(prepared.samples);
  originalSamples = std::move(prepared.original);
  sampleEdits = prepared.edits;
  sampleFile = prepared.file;
  waveform = prepared.waveform;
  position = 0;
  if (samples.getNumSamples() == 0)
    playing.store(false);
  attachDevice();
}

juce::String AudioEngine::restorePreparedState(const juce::var &state, PreparedSample prepared) {
  juce::String error;
  auto graph = prepareSequenceState(state, assetResolver, error, sequenceCacheSnapshot());
  if (!graph) return error;
  return restorePreparedState(state, std::move(prepared), std::move(graph));
}

juce::String AudioEngine::restorePreparedState(const juce::var &state, PreparedSample prepared,
                                              std::unique_ptr<PreparedSequence> preparedSequence) {
  if (prepared.error.isNotEmpty()) return prepared.error;
  SequenceDocument expected;
  if (!preparedSequence || (state.hasProperty("sequence") && !parseSequence(state["sequence"], expected)) ||
      juce::JSON::toString(serializeSequence(expected), true) != juce::JSON::toString(serializeSequence(preparedSequence->document), true))
    return juce::String::fromUTF8("복원할 패턴과 준비한 소리가 다릅니다.");
  DeviceMutation mutation(*this);
  const auto error = restoreNonSampleState(state, true);
  if (error.isNotEmpty()) return error;
  applyPreparedSequence(std::move(preparedSequence));
  applyPreparedSample(std::move(prepared));
  return {};
}

juce::String AudioEngine::restore(const juce::var &state) {
  if (needsSamplePreparation(state))
    return restorePreparedState(state, prepareSampleState(state));
  const auto error = restoreNonSampleState(state);
  if (error.isEmpty() && state["samplePath"].toString().isEmpty() && hasSample())
    applyPreparedSample({});
  return error;
}

juce::String AudioEngine::restoreNonSampleState(const juce::var &state, bool sequencePrepared) {
  DeviceMutation mutation(*this);
  const auto targetPluginPath = state.getProperty("pluginPath", "").toString();
  if (targetPluginPath.isNotEmpty() && !isValidPluginStateEncoding(state["pluginState"]))
    return juce::String::fromUTF8("플러그인 저장 상태의 형식이나 4MB 한도를 확인해 주세요.");
  const auto mixerError = trackRack.restore(state["mixer"], targetPluginPath.isEmpty() ? 0 : 1);
  if (mixerError.isNotEmpty()) return mixerError;
  SequenceDocument restoredSequence;
  if (state.hasProperty("sequence") && !parseSequence(state["sequence"], restoredSequence))
    return juce::String::fromUTF8("저장한 패턴 형식이 잘못됐습니다.");
  std::vector<IntentTarget> restoredLocks;
  if (state.hasProperty("locks") && !parseIntentLocks(state["locks"], intentTopology(restoredSequence), restoredLocks))
    return juce::String::fromUTF8("저장한 고정 대상이 잘못됐습니다. 원본 프로젝트를 보존해 주세요.");
  if (!sequencePrepared && juce::JSON::toString(serializeSequence(sequence.document()), true) !=
      juce::JSON::toString(serializeSequence(restoredSequence), true)) {
    const auto sequenceError = prepareSequence(restoredSequence);
    if (sequenceError.isNotEmpty()) return sequenceError;
  }
  juce::String error;
  const auto pluginPath = state.getProperty("pluginPath", "").toString();
  if (pluginPath.isEmpty()) {
    detachDevice();
    editorWindow.reset();
    if (plugin)
      plugin->removeListener(&listener);
    plugin.reset();
    pluginFile = juce::File();
    attachDevice();
  }
  if (pluginPath.isNotEmpty() && (pluginPath != pluginFile.getFullPathName() || hostedPluginFailed(plugin.get()))) {
    auto pluginError = loadPlugin(juce::File(pluginPath));
    if (pluginError.isNotEmpty())
      error = pluginError;
  }
  if (plugin && pluginPath == pluginFile.getFullPathName()) {
    if (!isValidPluginStateEncoding(state["pluginState"]))
      return juce::String::fromUTF8("플러그인 저장 상태의 형식이나 4MB 한도를 확인해 주세요.");
    juce::MemoryBlock restored;
    if (!restored.fromBase64Encoding(state["pluginState"].toString()))
      return juce::String::fromUTF8("플러그인 상태를 읽지 못했습니다.");
    detachDevice();
    plugin->setStateInformation(restored.getData(), static_cast<int>(restored.getSize()));
    attachDevice();
    if (hostedPluginFailed(plugin.get())) return hostedPluginError(plugin.get());
  }
  gain.store(juce::jlimit(0.0f, 1.0f, static_cast<float>(state.getProperty("outputGain", 0.2))));
  bypassed.store(static_cast<bool>(state.getProperty("bypassed", false)));
  if (error.isEmpty()) {
    intentLocks = std::move(restoredLocks);
    if (!intentLocks.empty()) {
      editorWindow.reset();
      for (int track = 0; track < mixerTrackCount; ++track)
        if (checkIntentPluginChanges(1u << track) != IntentGuardResult::Allowed) trackRack.closeEditor(track);
    }
  }
  pluginChanged.store(false);
  return error;
}

void AudioEngine::openEditor() {
  if (auto *hosted = dynamic_cast<HostedPlugin *>(plugin.get())) { hosted->openRemoteEditor(); return; }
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

juce::var AudioEngine::verifyTrackPlugins(const juce::File &file) {
  TrackPluginRack rack;
  rack.prepare(48000, 256, true);
  for (int track = 0; track < 4; ++track) {
    const auto error = rack.load(track, file, 0);
    if (error.isNotEmpty()) return object({{"ok", false}, {"error", error}, {"loaded", track}});
  }
  const auto before = rack.snapshot(0);
  const auto checkpoint = rack.persistentState();
  const auto fifthRejected = rack.load(4, file, 0).isNotEmpty() && rack.pluginCount() == 4;
  const auto initial = static_cast<double>(before["tracks"][0]["plugin"]["parameters"][0]["value"]);
  const auto next = initial < 0.5 ? 0.85 : 0.15;
  const auto editError = rack.edit(object({{"type", "track.setPluginParameter"}, {"trackIndex", 0},
                                           {"index", 0}, {"value", next}}));
  const auto edited = rack.snapshot(0);
  bool independent = editError.isEmpty() &&
      std::abs(static_cast<double>(edited["tracks"][0]["plugin"]["parameters"][0]["value"]) - initial) > 0.01;
  for (int track = 1; track < 4; ++track)
    independent = independent && std::abs(static_cast<double>(edited["tracks"][track]["plugin"]["parameters"][0]["value"]) -
        static_cast<double>(before["tracks"][track]["plugin"]["parameters"][0]["value"])) < 0.001;
  std::array<juce::AudioBuffer<float>, mixerTrackCount> buffers;
  for (auto &buffer : buffers) buffer.setSize(2, 256);
  juce::AudioBuffer<float> output(2, 256);
  double difference = 0, energy = 0;
  bool finite = true;
  for (int block = 0; block < 200; ++block) {
    for (auto &buffer : buffers) buffer.clear();
    for (int track = 0; track < 4; ++track)
      for (int channel = 0; channel < 2; ++channel)
        for (int frame = 0; frame < 256; ++frame)
          buffers[track].setSample(channel, frame, 0.03f * std::sin(static_cast<float>(block * 256 + frame) * (0.024f + track * 0.013f)));
    rack.process(buffers, output, 256);
    for (int frame = 0; frame < 256; ++frame) {
      float dry = 0;
      for (int track = 0; track < 4; ++track)
        dry += 0.03f * std::sin(static_cast<float>(block * 256 + frame) * (0.024f + track * 0.013f));
      const auto sample = output.getSample(0, frame);
      finite = finite && std::isfinite(sample);
      difference += std::abs(sample - dry);
      energy += std::abs(sample);
    }
  }
  rack.edit(object({{"type", "track.setPluginBypass"}, {"trackIndex", 2}, {"bypassed", true}}));
  const auto bypassed = static_cast<bool>(rack.snapshot(0)["tracks"][2]["plugin"]["bypassed"]);
  rack.edit(object({{"type", "track.removePlugin"}, {"trackIndex", 3}}));
  const auto removed = rack.pluginCount() == 3;
  const auto restoreError = rack.restore(checkpoint, 0);
  const auto restored = rack.snapshot(0);
  const auto restoredValue = static_cast<double>(restored["tracks"][0]["plugin"]["parameters"][0]["value"]);
  const bool restoredState = restoreError.isEmpty() && rack.pluginCount() == 4 && std::abs(restoredValue - initial) < 0.001;
  return object({{"ok", fifthRejected && independent && finite && difference > 0.001 && energy > 0.001 && bypassed && removed && restoredState},
                   {"instances", rack.pluginCount()}, {"plugin", before["tracks"][0]["plugin"]["name"]},
                   {"fifthRejected", fifthRejected}, {"parameterIsolation", independent}, {"finiteOutput", finite},
                   {"absoluteAudioDifference", difference}, {"outputAbsoluteEnergy", energy},
                   {"bypass", bypassed}, {"remove", removed}, {"stateRestore", restoredState},
                   {"latencyFrames", rack.latencyFrames()}});
}

juce::var AudioEngine::verifyPlugin(const juce::File &file) {
  auto error = loadPlugin(file);
  if (error.isNotEmpty())
    return object({{"ok", false}, {"error", error}});
  if (plugin->getParameters().isEmpty())
    return object({{"ok", false}, {"error", juce::String::fromUTF8("공개 파라미터가 없습니다.")}});
  plugin->setNonRealtime(true);
  plugin->prepareToPlay(48000, 256);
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

namespace ayotbi {
void AudioEngine::setPlaying(bool value) {
  if (!value) stopComparison();
  if (playing.load() == value) return;
  DeviceMutation mutation(*this);
  if (plugin && !hostedPluginFailed(plugin.get())) plugin->reset();
  trackRack.resetHostQueues();
  if (!value) sequenceReset.store(true);
  playing.store(value);
}
void AudioEngine::setBypassed(bool value) { DeviceMutation mutation(*this); if (plugin && bypassed.load() != value) plugin->reset(); bypassed.store(value); }
void AudioEngine::closeEditor() { editorWindow.reset(); if (auto *hosted = dynamic_cast<HostedPlugin *>(plugin.get())) hosted->closeRemoteEditor(); }
bool AudioEngine::hostFailed() const noexcept { return hostedPluginFailed(plugin.get()) || trackRack.hostFailed(); }
juce::String AudioEngine::pluginHostError() const { const auto master = hostedPluginError(plugin.get()); return master.isNotEmpty() ? master : trackRack.hostError(); }
}
