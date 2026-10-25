#include "host-events.h"
#include "hosted-plugin.h"
#include "../audio-engine/plugin-state-validation.h"
#include <chrono>
#include <cmath>
#include <thread>

namespace ayotbi {
namespace {
juce::var object(std::initializer_list<std::pair<juce::String, juce::var>> fields) {
  auto *value = new juce::DynamicObject(); for (const auto &[key, field] : fields) value->setProperty(key, field); return juce::var(value);
}
bool finiteNumber(const juce::var &value, double minimum, double maximum) {
  return (value.isInt() || value.isInt64() || value.isDouble()) && std::isfinite(static_cast<double>(value)) &&
         static_cast<double>(value) >= minimum && static_cast<double>(value) <= maximum;
}
}
class HostedPlugin::Parameter final : public juce::HostedAudioProcessorParameter {
public:
  Parameter(host::SharedAudio &audio, int index, const juce::var &metadata)
      : audio(audio), index(index), id(metadata["id"].toString()), name(metadata["name"].toString()), label(metadata["label"].toString()),
        defaultValue(static_cast<float>(metadata["defaultValue"])), steps(static_cast<int>(metadata["steps"])) {}
  float getValue() const override { return audio.current[index].load(); }
  void setValue(float value) override {
    if (!std::isfinite(value) || value < 0 || value > 1 || audio.fault.load()) return;
    audio.current[index].store(value); audio.desired[index].store(value); audio.dirty[index].store(1, std::memory_order_release);
  }
  float getDefaultValue() const override { return defaultValue; }
  juce::String getName(int maximum) const override { return name.substring(0, maximum); }
  juce::String getLabel() const override { return label; }
  juce::String getParameterID() const override { return id; }
  int getNumSteps() const override { return steps; }
  juce::String getText(float value, int maximum) const override { return juce::String(value, 4).substring(0, maximum); }
  float getValueForText(const juce::String &text) const override { return juce::jlimit(0.0f, 1.0f, text.getFloatValue()); }
  void notify() { const auto next = getValue(); if (next != lastNotified) { lastNotified = next; sendValueChangedMessageToListeners(next); } }
private:
  host::SharedAudio &audio; int index; juce::String id, name, label; float defaultValue, lastNotified = -1; int steps;
};
HostedPlugin::HostedPlugin(std::unique_ptr<host::WorkerProcess> process, const juce::var &metadata, juce::String &error)
    : AudioPluginInstance(BusesProperties().withInput("Input", juce::AudioChannelSet::stereo(), true)
                                          .withOutput("Output", juce::AudioChannelSet::stereo(), true)), worker(std::move(process)), shared(worker->audio()) {
  if (!shared || !readMetadata(metadata, true)) { if (shared) failure(host::Fault::Protocol); error = "HOST_METADATA_INVALID"; return; }
  getStateInformation(lastState);
  if (failed()) { error = this->error(); return; }
  startTimer(25);
}
HostedPlugin::~HostedPlugin() { stopTimer(); worker->stop(); }
bool HostedPlugin::readMetadata(const juce::var &metadata, bool constructing) {
  if (!metadata["description"].isString() || !metadata["parameters"].isArray() || metadata["parameters"].size() > host::maximumParameters ||
      !finiteNumber(metadata["latency"], 0, 480000) || !finiteNumber(metadata["tail"], 0, 3600) || !metadata["hasEditor"].isBool()) return false;
  const auto xml = juce::parseXML(metadata["description"].toString()); juce::PluginDescription actual;
  if (!xml || !actual.loadFromXml(*xml) || actual.pluginFormatName != "VST3") return false;
  const auto &entries = *metadata["parameters"].getArray();
  if (!constructing && (entries.size() != static_cast<int>(parameters.size()) || actual.name != description.name || actual.manufacturerName != description.manufacturerName || actual.version != description.version)) return false;
  for (int index = 0; index < entries.size(); ++index) {
    const auto &entry = entries[index];
    if (!finiteNumber(entry["index"], index, index) || !entry["id"].isString() || entry["id"].toString().length() > 512 || !entry["name"].isString() || entry["name"].toString().length() > 120 ||
        !entry["label"].isString() || entry["label"].toString().length() > 80 || !finiteNumber(entry["value"], 0, 1) ||
        !finiteNumber(entry["defaultValue"], 0, 1) || !finiteNumber(entry["steps"], 1, 2147483647)) return false;
    if (!constructing && (entry["id"].toString() != parameters[index]->getParameterID() || entry["name"].toString() != parameters[index]->getName(120))) return false;
    if (constructing) {
      auto parameter = std::make_unique<Parameter>(*shared, index, entry); parameters.push_back(parameter.get()); addHostedParameter(std::move(parameter));
    }
  }
  description = actual; tail = static_cast<double>(metadata["tail"]); editorAvailable = static_cast<bool>(metadata["hasEditor"]);
  setLatencySamples(static_cast<int>(metadata["latency"]) + (isNonRealtime() ? 0 : 2 * configuredBlock));
  changes = shared->changes.load(); return true;
}
bool HostedPlugin::isBusesLayoutSupported(const BusesLayout &layout) const {
  return layout.getMainInputChannelSet() == juce::AudioChannelSet::stereo() && layout.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}
bool HostedPlugin::failed() const noexcept { return !shared || shared->fault.load() != 0; }
juce::String HostedPlugin::error() const { return failed() ? juce::String(host::faultCode(shared ? static_cast<host::Fault>(shared->fault.load()) : host::Fault::Control)) : juce::String(); }
void HostedPlugin::failure(host::Fault fault) noexcept { if (shared) host::fail(*shared, fault); }
void HostedPlugin::prepareToPlay(double rate, int block) {
  ready = false;
  if (failed() || block < 1 || block > host::maximumFrames || !std::isfinite(rate)) { failure(host::Fault::Shape); return; }
  juce::var reply; configuredBlock = block;
  if (!worker->request(object({{"type", "prepare"}, {"sampleRate", rate}, {"blockSize", block}, {"offline", isNonRealtime()}}), reply) || !readMetadata(reply, false)) { failure(host::Fault::Control); return; }
  resetQueues(isNonRealtime() ? 0 : 2 * block); ready = true;
}
void HostedPlugin::resetQueues(int delay) {
  writeIndex = readIndex = 0; fifoRead = 0; fifoWrite = delay; fifoCount = delay;
  for (auto &channel : fifo) std::fill(channel.begin(), channel.end(), 0.0f);
}
bool HostedPlugin::collect() {
  for (int count = 0; count < host::ringSize && readIndex != writeIndex; ++count) {
    auto &slot = shared->slots[readIndex % host::ringSize];
    if (slot.state.load(std::memory_order_acquire) != 2) break;
    const auto frames = static_cast<int>(slot.frames);
    if (frames < 1 || frames > host::maximumFrames || frames > fifoFrames - fifoCount) { failure(host::Fault::Protocol); return false; }
    for (int frame = 0; frame < frames; ++frame) {
      for (int channel = 0; channel < 2; ++channel) {
        const auto value = slot.channels[channel][frame];
        if (!std::isfinite(value)) { failure(host::Fault::Audio); return false; }
        fifo[channel][fifoWrite] = value;
      }
      fifoWrite = (fifoWrite + 1) % fifoFrames;
    }
    fifoCount += frames; slot.state.store(0, std::memory_order_release); ++readIndex;
  }
  return true;
}
void HostedPlugin::processBlock(juce::AudioBuffer<float> &buffer, juce::MidiBuffer &) {
  const auto frames = buffer.getNumSamples();
  if (!ready || failed() || buffer.getNumChannels() != 2 || frames < 1 || frames > configuredBlock || frames > host::maximumFrames) { failure(host::Fault::Shape); buffer.clear(); return; }
  if (!collect()) { buffer.clear(); return; }
  auto &slot = shared->slots[writeIndex % host::ringSize];
  if (slot.state.load(std::memory_order_acquire) != 0) { failure(host::Fault::Deadline); buffer.clear(); return; }
  slot.frames = static_cast<std::uint32_t>(frames);
  for (int channel = 0; channel < 2; ++channel) std::copy_n(buffer.getReadPointer(channel), frames, slot.channels[channel].data());
  slot.state.store(1, std::memory_order_release); ++writeIndex;
  if (isNonRealtime()) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (fifoCount < frames && !failed()) {
      if (!collect()) break;
      if (std::chrono::steady_clock::now() >= deadline) { failure(host::Fault::Deadline); break; }
      if (fifoCount < frames) std::this_thread::sleep_for(std::chrono::microseconds(50));
    }
  }
  if (fifoCount < frames || failed()) { failure(host::Fault::Deadline); buffer.clear(); return; }
  for (int frame = 0; frame < frames; ++frame) {
    for (int channel = 0; channel < 2; ++channel) buffer.setSample(channel, frame, fifo[channel][fifoRead]);
    fifoRead = (fifoRead + 1) % fifoFrames;
  }
  fifoCount -= frames;
}
void HostedPlugin::getStateInformation(juce::MemoryBlock &state) {
  juce::var response;
  if (!failed() && worker->request(object({{"type", "getState"}}), response) && isValidPluginStateEncoding(response["state"])) {
    juce::MemoryBlock next; if (next.fromBase64Encoding(response["state"].toString())) lastState = std::move(next); else failure(host::Fault::Protocol);
  } else failure(host::Fault::Control);
  state = lastState;
}
void HostedPlugin::setStateInformation(const void *data, int bytes) {
  if (bytes < 0 || static_cast<std::size_t>(bytes) > host::maximumStateBytes || failed()) { failure(host::Fault::Control); return; }
  juce::MemoryBlock next(data, static_cast<std::size_t>(bytes)); juce::var response;
  if (!worker->request(object({{"type", "setState"}, {"state", next.toBase64Encoding()}}), response) || !readMetadata(response, false)) { failure(host::Fault::Control); return; }
  lastState = std::move(next);
  resetQueues(isNonRealtime() ? 0 : 2 * configuredBlock);
}
void HostedPlugin::reset() {
  if (failed()) return;
  juce::var response;
  if (!worker->request(object({{"type", "reset"}}), response)) { failure(host::Fault::Control); return; }
  resetQueues(isNonRealtime() ? 0 : 2 * configuredBlock);
}
bool HostedPlugin::flush() {
  if (failed()) return false;
  juce::var response;
  if (!worker->request(object({{"type", "flush"}}), response)) { failure(host::Fault::Control); return false; }
  return true;
}
void HostedPlugin::openRemoteEditor() {
  juce::var response; if (failed() || !worker->request(object({{"type", "openEditor"}}), response)) failure(host::Fault::Control);
}
void HostedPlugin::closeRemoteEditor() {
  if (failed()) return;
  juce::var response; if (!worker->request(object({{"type", "closeEditor"}}), response)) failure(host::Fault::Control);
}
void HostedPlugin::timerCallback() {
  if (!worker->running()) failure(host::Fault::Died);
  if (failed()) { recordPluginHostEvent("host-failed", error(), description.name); worker->terminate(); stopTimer(); updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true)); return; }
  if (shared->latency.load() > 480000) { failure(host::Fault::Protocol); return; }
  const auto latency = static_cast<int>(shared->latency.load()) + (isNonRealtime() ? 0 : 2 * configuredBlock);
  if (latency != getLatencySamples()) setLatencySamples(latency);
  const auto next = shared->changes.load();
  if (next != changes) { changes = next; for (auto *parameter : parameters) parameter->notify(); updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true)); }
}
std::unique_ptr<juce::AudioPluginInstance> createHostedPlugin(const juce::PluginDescription &description, double rate, int block, bool offline, juce::String &error) {
  auto process = std::make_unique<host::WorkerProcess>();
  if (!process->start(host::workerExecutable(), "host", error)) return {};
  juce::var metadata;
  if (!process->request(object({{"type", "load"}, {"description", description.createXml()->toString()}, {"sampleRate", rate}, {"blockSize", block}, {"offline", offline}}), metadata, 10000)) { error = "PLUGIN_HOST_LOAD_FAILED"; recordPluginHostEvent("load-failed", error, description.name); return {}; }
  auto plugin = std::make_unique<HostedPlugin>(std::move(process), metadata, error);
  if (plugin->failed()) return {};
  plugin->setNonRealtime(offline); plugin->setRateAndBufferSizeDetails(rate, block); plugin->prepareToPlay(rate, block);
  if (plugin->failed()) { error = plugin->error(); return {}; }
  return plugin;
}
std::unique_ptr<juce::AudioPluginInstance> createHostedPlugin(const juce::File &file, double rate, int block, bool offline, juce::String &error) {
  if (!file.isDirectory() || !file.hasFileExtension("vst3")) { error = "PLUGIN_VST3_REQUIRED"; return {}; }
  host::WorkerProcess scanner;
  if (!scanner.start(host::workerExecutable(), "scan", error)) return {};
  juce::var scanned;
  if (!scanner.request(object({{"type", "scan"}, {"path", file.getFullPathName()}}), scanned, 10000) || !scanned["description"].isString()) { error = "PLUGIN_SCAN_FAILED"; if (scanner.audio() && scanner.audio()->fault.load()) error += ":" + juce::String(host::faultCode(static_cast<host::Fault>(scanner.audio()->fault.load()))); recordPluginHostEvent("scan-failed", error, file.getFileName()); return {}; }
  const auto xml = juce::parseXML(scanned["description"].toString()); juce::PluginDescription description;
  if (!xml || !description.loadFromXml(*xml) || description.pluginFormatName != "VST3" || description.fileOrIdentifier != file.getFullPathName()) { error = "PLUGIN_SCAN_INVALID"; return {}; }
  scanner.stop(); return createHostedPlugin(description, rate, block, offline, error);
}
bool hostedPluginFailed(const juce::AudioProcessor *plugin) noexcept { const auto *hosted = dynamic_cast<const HostedPlugin *>(plugin); return hosted && hosted->failed(); }
juce::String hostedPluginError(const juce::AudioProcessor *plugin) { const auto *hosted = dynamic_cast<const HostedPlugin *>(plugin); return hosted ? hosted->error() : juce::String(); }
bool flushHostedPlugin(juce::AudioProcessor *plugin) { auto *hosted = dynamic_cast<HostedPlugin *>(plugin); return !hosted || hosted->flush(); }
} // namespace ayotbi

#ifdef AYOTBI_HOST_TESTS
namespace ayotbi {
std::unique_ptr<HostedPlugin> createTestHostedPlugin(const juce::String &mode, bool offline, juce::String &error) {
  auto process = std::make_unique<host::WorkerProcess>(); if (!process->start(host::workerExecutable(), mode, error)) return {};
  juce::var metadata; if (!process->request(object({{"type", "load"}}), metadata)) return {};
  auto plugin = std::make_unique<HostedPlugin>(std::move(process), metadata, error); if (plugin->failed()) return {};
  plugin->setNonRealtime(offline); plugin->setRateAndBufferSizeDetails(48000, 256); plugin->prepareToPlay(48000, 256);
  if (plugin->failed()) return {}; return plugin;
}
}
#endif
