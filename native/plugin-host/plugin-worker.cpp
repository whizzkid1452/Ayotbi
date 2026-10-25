#include "host-ipc.h"
#include "../audio-engine/plugin-state-validation.h"
#include <juce_audio_utils/juce_audio_utils.h>
#include <chrono>
#include <cmath>
#include <poll.h>
#include <sys/socket.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace ayotbi::host {
namespace {
juce::var object(std::initializer_list<std::pair<juce::String, juce::var>> fields) {
  auto *value = new juce::DynamicObject(); for (const auto &[key, field] : fields) value->setProperty(key, field); return juce::var(value);
}
bool keys(const juce::var &value, std::initializer_list<juce::String> expected) {
  const auto *data = value.getDynamicObject(); if (!data || data->getProperties().size() != static_cast<int>(expected.size())) return false;
  for (const auto &key : expected) if (!data->hasProperty(key)) return false; return true;
}
bool integer(const juce::var &value, int minimum, int maximum) {
  if (!value.isDouble() && !value.isInt() && !value.isInt64()) return false;
  const auto number = static_cast<double>(value); return std::isfinite(number) && number >= minimum && number <= maximum && std::floor(number) == number;
}
class PluginWorker final : public juce::JUCEApplication {
public:
  const juce::String getApplicationName() override { return "Ayotbi Plugin Worker"; }
  const juce::String getApplicationVersion() override { return "1"; }
  bool moreThanOneInstanceAllowed() override { return true; }
  void initialise(const juce::String &arguments) override {
    mode = arguments.trim();
    if (mode != "host" && mode != "scan" && !mode.startsWith("test-")) { setApplicationReturnValue(2); quit(); return; }
    struct stat status{};
    if (::fstat(4, &status) != 0 || status.st_size != sizeof(SharedAudio)) { setApplicationReturnValue(2); quit(); return; }
    const auto region = ::mmap(nullptr, sizeof(SharedAudio), PROT_READ | PROT_WRITE, MAP_SHARED, 4, 0);
    if (region == MAP_FAILED) { setApplicationReturnValue(2); quit(); return; }
    shared = static_cast<SharedAudio *>(region);
    if (shared->signature != magic || shared->protocol != version) { setApplicationReturnValue(2); quit(); return; }
    configureSocket(3);
    juce::addDefaultFormatsToManager(formats);
    reader = std::thread([this] {
      while (!stopping.load()) {
        pollfd waiting{3, POLLIN, 0};
        const auto ready = ::poll(&waiting, 1, 250);
        if (ready == 0) continue;
        if (ready < 0) break;
        std::string raw;
        if (!readFrame(3, raw, 3000)) break;
        juce::var request;
        if (juce::JSON::parse(juce::String::fromUTF8(raw.data(), static_cast<int>(raw.size())), request).failed()) break;
        juce::MessageManager::callAsync([this, request] {
          const auto response = handle(request);
          if (!writeFrame(3, juce::JSON::toString(response, true).toStdString(), 3000)) quit();
        });
      }
      if (!stopping.load()) ::_exit(74);
    });
  }
  void shutdown() override {
    stopping.store(true); ::shutdown(3, SHUT_RDWR);
    if (reader.joinable()) reader.join();
    // 정지에 응답하지 않는 plugin은 parent가 deadline에 process를 종료한다.
    if (audio.joinable()) audio.join();
    editor.reset(); if (plugin) plugin->removeListener(&listener); plugin.reset();
    if (shared) ::munmap(shared, sizeof(SharedAudio));
  }
private:
  struct Listener final : juce::AudioProcessorListener {
    PluginWorker &owner;
    explicit Listener(PluginWorker &owner) : owner(owner) {}
    void audioProcessorParameterChanged(juce::AudioProcessor *, int index, float value) override {
      if (owner.shared && index >= 0 && index < maximumParameters && std::isfinite(value)) {
        owner.shared->current[index].store(juce::jlimit(0.0f, 1.0f, value)); owner.shared->changes.fetch_add(1);
      }
    }
    void audioProcessorChanged(juce::AudioProcessor *, const ChangeDetails &) override { if (owner.shared) owner.shared->changes.fetch_add(1); }
  } listener{*this};
  void applyParameters() {
    if (!plugin) return;
    const auto &parameters = plugin->getParameters();
    for (int index = 0; index < parameters.size(); ++index)
      if (shared->dirty[index].exchange(0)) { parameters[index]->beginChangeGesture(); parameters[index]->setValueNotifyingHost(shared->desired[index].load()); parameters[index]->endChangeGesture(); }
  }
  juce::var metadata() {
    juce::PluginDescription description; plugin->fillInPluginDescription(description);
    juce::Array<juce::var> parameters;
    for (int index = 0; index < plugin->getParameters().size(); ++index) {
      const auto *parameter = plugin->getParameters()[index]; const auto value = parameter->getValue();
      const auto *hosted = dynamic_cast<const juce::HostedAudioProcessorParameter *>(parameter);
      const auto parameterId = hosted ? hosted->getParameterID() : juce::String();
      if (parameterId.length() > 512) return object({{"ok", false}, {"code", "INVALID_PARAMETER_ID"}});
      if (!std::isfinite(value) || value < 0 || value > 1) return object({{"ok", false}, {"code", "INVALID_PARAMETER"}});
      shared->current[index].store(value); shared->desired[index].store(value);
      parameters.add(object({{"index", index}, {"id", parameterId}, {"name", parameter->getName(120)}, {"label", parameter->getLabel().substring(0, 80)},
                              {"value", value}, {"defaultValue", parameter->getDefaultValue()}, {"steps", parameter->getNumSteps()}}));
    }
    shared->parameterCount.store(static_cast<std::uint32_t>(parameters.size()));
    const auto latency = plugin->getLatencySamples(); const auto tail = plugin->getTailLengthSeconds();
    if (latency < 0 || latency > 480000 || !std::isfinite(tail) || tail < 0) return object({{"ok", false}, {"code", "INVALID_LATENCY"}});
    shared->latency.store(static_cast<std::uint32_t>(latency));
    return object({{"ok", true}, {"description", description.createXml()->toString()}, {"parameters", parameters},
                   {"latency", latency}, {"tail", tail}, {"hasEditor", plugin->hasEditor()}});
  }
  bool prepare(const juce::var &request) {
    if (!integer(request["blockSize"], 1, maximumFrames) || !integer(request["sampleRate"], 8000, 192000) || !request["offline"].isBool()) return false;
    const juce::ScopedLock lock(plugin->getCallbackLock());
    const auto offline = static_cast<bool>(request["offline"]);
    if (plugin->isNonRealtime() != offline) plugin->releaseResources();
    plugin->setNonRealtime(offline);
    // VST3 prepare owns its sample-rate cache. Pre-setting it can skip real setup.
    plugin->prepareToPlay(static_cast<double>(request["sampleRate"]), static_cast<int>(request["blockSize"]));
    for (auto &slot : shared->slots) slot.state.store(0); cursor.store(0); shared->fault.store(0);
    return true;
  }
  juce::var handle(const juce::var &request) {
    const auto type = request["type"].toString();
    const auto rejected = [] { return object({{"ok", false}, {"code", "INVALID_WORKER_REQUEST"}}); };
    if (mode.startsWith("test-audio")) {
      const auto meta = [this] {
        juce::PluginDescription description; description.name = "Test Gain"; description.manufacturerName = "Ayotbi";
        description.version = "1"; description.pluginFormatName = "VST3"; description.fileOrIdentifier = "test://gain";
        description.numInputChannels = description.numOutputChannels = 2;
        return object({{"ok", true}, {"description", description.createXml()->toString()}, {"latency", 0}, {"tail", 0}, {"hasEditor", false},
          {"parameters", juce::Array<juce::var>{object({{"index", 0}, {"id", "test-gain"}, {"name", "Gain"}, {"label", ""}, {"value", shared->current[0].load()}, {"defaultValue", 0.5}, {"steps", 2147483647}})}}});
      };
      if (type == "load") {
        shared->current[0].store(0.5f); shared->desired[0].store(0.5f); shared->parameterCount.store(1);
        audio = std::thread([this] {
          while (!stopping.load()) {
            if (shared->slots[cursor.load() % ringSize].state.load(std::memory_order_acquire) != 1) { std::this_thread::sleep_for(std::chrono::microseconds(50)); continue; }
            const juce::ScopedLock lock(testAudioLock);
            const auto index = cursor.load();
            auto &slot = shared->slots[index % ringSize];
            if (slot.state.load(std::memory_order_acquire) != 1) continue;
            if (mode == "test-audio-crash") ::_exit(79);
            if (mode == "test-audio-hang") { while (!stopping.load()) std::this_thread::sleep_for(std::chrono::milliseconds(50)); return; }
            if (mode == "test-audio-malformed") slot.frames = maximumFrames + 1;
            else for (int channel = 0; channel < 2; ++channel) for (std::uint32_t frame = 0; frame < slot.frames; ++frame) slot.channels[channel][frame] *= shared->current[0].load();
            slot.state.store(2, std::memory_order_release); cursor.store(index + 1);
          }
        });
        return meta();
      }
      if (type == "prepare" || type == "reset") { const juce::ScopedLock lock(testAudioLock); for (auto &slot : shared->slots) slot.state.store(0); cursor.store(0); return meta(); }
      if (type == "getState") { const auto gain = shared->current[0].load(); juce::MemoryBlock state(&gain, sizeof(gain)); return object({{"ok", true}, {"state", state.toBase64Encoding()}}); }
      if (type == "setState") { juce::MemoryBlock state; if (!isValidPluginStateEncoding(request["state"]) || !state.fromBase64Encoding(request["state"].toString()) || state.getSize() != sizeof(float)) return rejected(); float gain; std::memcpy(&gain, state.getData(), sizeof(float)); shared->current[0].store(gain); return meta(); }
      if (type == "flush") { shared->current[0].store(shared->desired[0].load()); shared->dirty[0].store(0); return meta(); }
      return object({{"ok", true}});
    }
    if (mode.startsWith("test-")) {
      if (mode == "test-crash" || type == "test-crash") ::_exit(73);
      if (mode == "test-hang" || type == "test-hang") { for (;;) std::this_thread::sleep_for(std::chrono::seconds(1)); }
      if (mode == "test-malformed" || type == "test-malformed") { const std::uint32_t invalid[3]{magic, version, 0xffffffff}; ::write(3, invalid, sizeof(invalid)); return rejected(); }
      return object({{"ok", true}});
    }
    if (type == "scan") {
      if (mode != "scan" || !keys(request, {"type", "path"}) || !request["path"].isString()) return rejected();
      const juce::File file(request["path"].toString());
      if (!file.isDirectory() || !file.hasFileExtension("vst3")) return rejected();
      juce::OwnedArray<juce::PluginDescription> descriptions;
      for (auto *format : formats.getFormats()) if (format->getName() == "VST3") format->findAllTypesForFile(descriptions, file.getFullPathName());
      if (descriptions.isEmpty()) return object({{"ok", false}, {"code", "SCAN_EMPTY"}});
      return object({{"ok", true}, {"description", descriptions[0]->createXml()->toString()}});
    }
    if (type == "load") {
      if (mode != "host" || plugin || !keys(request, {"type", "description", "sampleRate", "blockSize", "offline"}) || !request["description"].isString()) return rejected();
      const auto xml = juce::parseXML(request["description"].toString()); juce::PluginDescription description;
      if (!xml || !description.loadFromXml(*xml) || description.pluginFormatName != "VST3") return rejected();
      const juce::File file(description.fileOrIdentifier);
      if (!file.isDirectory() || !file.hasFileExtension("vst3") || !integer(request["sampleRate"], 8000, 192000) || !integer(request["blockSize"], 1, maximumFrames)) return rejected();
      juce::String error; plugin = formats.createPluginInstance(description, static_cast<double>(request["sampleRate"]), static_cast<int>(request["blockSize"]), error);
      if (!plugin) return object({{"ok", false}, {"code", "LOAD_FAILED"}});
      auto layout = plugin->getBusesLayout();
      if (layout.inputBuses.isEmpty() || layout.outputBuses.isEmpty()) { plugin.reset(); return rejected(); }
      layout.inputBuses.set(0, juce::AudioChannelSet::stereo()); layout.outputBuses.set(0, juce::AudioChannelSet::stereo());
      if (!plugin->setBusesLayout(layout) || plugin->getTotalNumInputChannels() != 2 || plugin->getTotalNumOutputChannels() != 2 || plugin->getParameters().size() > maximumParameters || !prepare(request)) { plugin.reset(); return rejected(); }
      plugin->addListener(&listener); const auto response = metadata();
      if (!static_cast<bool>(response["ok"])) { plugin->removeListener(&listener); plugin.reset(); return response; }
      audio = std::thread([this] { processAudio(); }); return response;
    }
    if (type == "quit" && keys(request, {"type"})) { quit(); return object({{"ok", true}}); }
    if (!plugin) return rejected();
    if (type == "prepare") {
      if (!keys(request, {"type", "sampleRate", "blockSize", "offline"}) || !prepare(request)) return rejected(); return metadata();
    }
    if (type == "getState") {
      if (!keys(request, {"type"})) return rejected();
      const juce::ScopedLock lock(plugin->getCallbackLock()); applyParameters(); juce::MemoryBlock state; plugin->getStateInformation(state);
      if (state.getSize() > maximumStateBytes) return object({{"ok", false}, {"code", "STATE_LIMIT"}});
      return object({{"ok", true}, {"state", state.toBase64Encoding()}});
    }
    if (type == "setState") {
      if (!keys(request, {"type", "state"}) || !isValidPluginStateEncoding(request["state"])) return rejected();
      const juce::ScopedLock lock(plugin->getCallbackLock()); juce::MemoryBlock state;
      if (!state.fromBase64Encoding(request["state"].toString())) return rejected();
      plugin->setStateInformation(state.getData(), static_cast<int>(state.getSize()));
      for (auto &slot : shared->slots) slot.state.store(0); cursor.store(0);
      return metadata();
    }
    if (type == "reset") {
      if (!keys(request, {"type"})) return rejected();
      const juce::ScopedLock lock(plugin->getCallbackLock()); plugin->reset();
      for (auto &slot : shared->slots) slot.state.store(0); cursor.store(0); return object({{"ok", true}});
    }
    if (type == "flush") {
      if (!keys(request, {"type"})) return rejected(); const juce::ScopedLock lock(plugin->getCallbackLock()); applyParameters(); shared->latency.store(static_cast<std::uint32_t>(std::max(0, plugin->getLatencySamples()))); return object({{"ok", true}});
    }
    if (type == "openEditor") {
      if (!keys(request, {"type"})) return rejected();
      if (!editor) {
        auto *component = plugin->createEditorAndMakeActive(); if (!component) component = new juce::GenericAudioProcessorEditor(*plugin);
        class Window final : public juce::DocumentWindow { public: Window(const juce::String &name, juce::AudioProcessorEditor *content) : DocumentWindow(name, juce::Colours::black, closeButton) { setUsingNativeTitleBar(true); setContentOwned(content, true); centreWithSize(content->getWidth(), content->getHeight()); } void closeButtonPressed() override { setVisible(false); } };
        editor = std::make_unique<Window>(plugin->getName(), component);
      }
      editor->setVisible(true); editor->toFront(true); return object({{"ok", true}});
    }
    if (type == "closeEditor") { if (!keys(request, {"type"})) return rejected(); editor.reset(); return object({{"ok", true}}); }
    return rejected();
  }
  void processAudio() {
    juce::MidiBuffer midi;
    while (!stopping.load()) {
      auto &pending = shared->slots[cursor.load() % ringSize];
      if (pending.state.load(std::memory_order_acquire) != 1) { std::this_thread::sleep_for(std::chrono::microseconds(50)); continue; }
      const juce::ScopedLock lock(plugin->getCallbackLock());
      const auto index = cursor.load(); auto &slot = shared->slots[index % ringSize];
      if (slot.state.load(std::memory_order_acquire) != 1) continue;
      const auto frames = slot.frames;
      if (frames == 0 || frames > maximumFrames || shared->fault.load()) { fail(*shared, Fault::Shape); return; }
      applyParameters(); float *channels[]{slot.channels[0].data(), slot.channels[1].data()};
      std::array<std::array<float, maximumFrames>, 2> before;
      for (int channel = 0; channel < 2; ++channel) std::copy_n(channels[channel], frames, before[channel].data());
      juce::AudioBuffer<float> buffer(channels, 2, static_cast<int>(frames)); midi.clear(); plugin->processBlock(buffer, midi);
      bool changed = false;
      for (int channel = 0; channel < 2; ++channel) {
        if (buffer.getReadPointer(channel) != channels[channel]) std::copy_n(buffer.getReadPointer(channel), frames, channels[channel]);
        for (std::uint32_t frame = 0; frame < frames; ++frame) if (std::abs(channels[channel][frame] - before[channel][frame]) > 0.0000001f) changed = true;
      }
      shared->processedAudioBlocks.fetch_add(1); if (changed) shared->changedAudioBlocks.fetch_add(1);
      for (int channel = 0; channel < 2; ++channel) for (std::uint32_t frame = 0; frame < frames; ++frame)
        if (!std::isfinite(slot.channels[channel][frame])) { fail(*shared, Fault::Audio); return; }
      shared->latency.store(static_cast<std::uint32_t>(std::max(0, plugin->getLatencySamples())));
      slot.state.store(2, std::memory_order_release); cursor.store(index + 1);
    }
  }
  juce::String mode;
  juce::AudioPluginFormatManager formats;
  std::unique_ptr<juce::AudioPluginInstance> plugin;
  std::unique_ptr<juce::DocumentWindow> editor;
  SharedAudio *shared = nullptr;
  std::atomic<bool> stopping{false};
  std::atomic<std::uint32_t> cursor{0};
  juce::CriticalSection testAudioLock;
  std::thread reader, audio;
};
} // namespace
} // namespace ayotbi::host
START_JUCE_APPLICATION(ayotbi::host::PluginWorker)
