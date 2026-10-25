#include "../plugin-host/hosted-plugin.h"
#include "track-plugin-rack.h"
#include "../audio-engine/plugin-state-validation.h"
#include <cmath>
#include <limits>

namespace ayotbi {
namespace {
juce::var object(std::initializer_list<std::pair<juce::String, juce::var>> fields) {
  auto *value = new juce::DynamicObject();
  for (const auto &[key, field] : fields) value->setProperty(key, field);
  return juce::var(value);
}
bool keys(const juce::var &value, std::initializer_list<juce::String> names) {
  const auto *data = value.getDynamicObject();
  if (!data || data->getProperties().size() != static_cast<int>(names.size())) return false;
  for (const auto &name : names) if (!data->hasProperty(name)) return false;
  return true;
}
bool number(const juce::var &value, double minimum, double maximum, bool integer = false) {
  if (!value.isInt() && !value.isInt64() && !value.isDouble()) return false;
  const auto decoded = static_cast<double>(value);
  return std::isfinite(decoded) && decoded >= minimum && decoded <= maximum &&
         (!integer || std::floor(decoded) == decoded);
}
bool validMix(const juce::var &value) {
  return number(value["gain"], 0, 1) && number(value["pan"], -1, 1) &&
         value["muted"].isBool() && value["solo"].isBool();
}
TrackMix decodeMix(const juce::var &value) {
  return {static_cast<float>(value["gain"]), static_cast<float>(value["pan"]),
          static_cast<bool>(value["muted"]), static_cast<bool>(value["solo"])};
}
} // namespace

bool validMixerOperation(const juce::var &operation) {
  const auto type = operation["type"].toString();
  if (!number(operation["trackIndex"], 0, 7, true)) return false;
  if (type == "mixer.setTrack")
    return keys(operation, {"type", "trackIndex", "gain", "pan", "muted", "solo"}) && validMix(operation);
  if (type == "track.setPluginParameter")
    return keys(operation, {"type", "trackIndex", "index", "value"}) &&
           number(operation["index"], 0, 65535, true) && number(operation["value"], 0, 1);
  if (type == "track.setPluginBypass")
    return keys(operation, {"type", "trackIndex", "bypassed"}) && operation["bypassed"].isBool();
  return keys(operation, {"type", "trackIndex"}) &&
         (type == "track.choosePlugin" || type == "track.openPluginEditor" || type == "track.removePlugin");
}

TrackPluginRack::TrackPluginRack() = default;
TrackPluginRack::~TrackPluginRack() {
  for (int track = 0; track < mixerTrackCount; ++track) remove(track);
}
int TrackPluginRack::pluginCount() const {
  int count = 0;
  for (const auto &slot : slots) if (slot.plugin) ++count;
  return count;
}

void TrackPluginRack::prepare(double rate, int maximumBlock, bool offline) {
  nonRealtime = offline;
  sampleRate = rate;
  blockSize = maximumBlock;
  for (auto &slot : slots)
    if (slot.plugin) {
      slot.plugin->releaseResources();
      slot.plugin->setNonRealtime(nonRealtime);
      slot.plugin->setRateAndBufferSizeDetails(rate, maximumBlock);
      slot.plugin->prepareToPlay(rate, maximumBlock);
    }
  refreshLatency();
}

std::unique_ptr<juce::AudioPluginInstance> TrackPluginRack::create(const juce::File &file, juce::String &error) {
  if (!file.isDirectory() || !file.hasFileExtension("vst3")) {
    error = juce::String::fromUTF8("VST3 번들을 선택해 주세요.");
    return {};
  }
  auto plugin = createHostedPlugin(file, sampleRate, blockSize, nonRealtime, error);
  if (!plugin) return {};
  auto layout = plugin->getBusesLayout();
  if (layout.inputBuses.isEmpty() || layout.outputBuses.isEmpty()) {
    error = juce::String::fromUTF8("스테레오 오디오 이펙트가 필요합니다.");
    return {};
  }
  layout.inputBuses.set(0, juce::AudioChannelSet::stereo());
  layout.outputBuses.set(0, juce::AudioChannelSet::stereo());
  if (!plugin->setBusesLayout(layout) || plugin->getTotalNumInputChannels() != 2 || plugin->getTotalNumOutputChannels() != 2) {
    error = juce::String::fromUTF8("스테레오 입출력 이펙트가 필요합니다.");
    return {};
  }
  plugin->setNonRealtime(nonRealtime);
  plugin->setRateAndBufferSizeDetails(sampleRate, blockSize);
  plugin->prepareToPlay(sampleRate, blockSize);
  if (plugin->getLatencySamples() < 0 || plugin->getLatencySamples() > maximumCompensationFrames) {
    error = juce::String::fromUTF8("현재 지원하는 플러그인 지연은 2초 이하입니다.");
    return {};
  }
  return plugin;
}

void TrackPluginRack::assign(int track, std::unique_ptr<juce::AudioPluginInstance> plugin, const juce::File &file) {
  remove(track);
  auto &slot = slots[track];
  slot.plugin = std::move(plugin);
  slot.file = file;
  slot.listener = std::make_unique<Listener>(changed, track);
  slot.plugin->addListener(slot.listener.get());
}

juce::String TrackPluginRack::load(int track, const juce::File &file, int reservedMasterSlots) {
  if (track < 0 || track >= mixerTrackCount) return juce::String::fromUTF8("트랙을 확인해 주세요.");
  if (!slots[track].plugin && pluginCount() + reservedMasterSlots >= 4)
    return juce::String::fromUTF8("플러그인은 기존 마스터를 포함해 최대 4개까지 사용할 수 있습니다.");
  juce::String error;
  auto next = create(file, error);
  if (!next) return error.isEmpty() ? juce::String::fromUTF8("플러그인을 열지 못했습니다.") : error;
  assign(track, std::move(next), file);
  refreshLatency();
  changed.store(0);
  return {};
}

void TrackPluginRack::remove(int track) {
  auto &slot = slots[track];
  slot.editor.reset();
  if (slot.plugin) {
    slot.plugin->removeListener(slot.listener.get());
    slot.plugin->releaseResources();
  }
  slot.plugin.reset();
  slot.listener.reset();
  slot.file = juce::File();
  slot.bypassed = false;
}

juce::String TrackPluginRack::edit(const juce::var &operation) {
  if (!validMixerOperation(operation)) return juce::String::fromUTF8("믹서 편집 값을 확인해 주세요.");
  const auto track = static_cast<int>(operation["trackIndex"]);
  const auto type = operation["type"].toString();
  auto &slot = slots[track];
  if (type == "mixer.setTrack") settings[track] = decodeMix(operation);
  else if (type == "track.removePlugin") {
    remove(track);
    refreshLatency();
  } else {
    if (!slot.plugin) return juce::String::fromUTF8("이 트랙에 플러그인을 먼저 넣어 주세요.");
    if (type == "track.setPluginBypass") {
      if (slot.bypassed != static_cast<bool>(operation["bypassed"])) slot.plugin->reset();
      if (hostedPluginFailed(slot.plugin.get())) return hostedPluginError(slot.plugin.get());
      slot.bypassed = static_cast<bool>(operation["bypassed"]);
      refreshLatency();
    } else if (type == "track.setPluginParameter") {
      const auto index = static_cast<int>(operation["index"]);
      if (index >= slot.plugin->getParameters().size()) return juce::String::fromUTF8("파라미터를 찾지 못했습니다.");
      auto *parameter = slot.plugin->getParameters()[index];
      parameter->beginChangeGesture();
      parameter->setValueNotifyingHost(static_cast<float>(operation["value"]));
      parameter->endChangeGesture();
      if (!flushHostedPlugin(slot.plugin.get())) return hostedPluginError(slot.plugin.get());
      if (!refreshLatency()) return lastError;
    } else if (type == "track.openPluginEditor") openEditor(track);
  }
  changed.store(0);
  return {};
}

void TrackPluginRack::closeEditor(int track) {
  if (track < 0 || track >= mixerTrackCount) return;
  slots[track].editor.reset();
  if (auto *hosted = dynamic_cast<HostedPlugin *>(slots[track].plugin.get())) hosted->closeRemoteEditor();
}
void TrackPluginRack::openEditor(int track) {
  auto &slot = slots[track];
  if (!slot.plugin) return;
  if (auto *hosted = dynamic_cast<HostedPlugin *>(slot.plugin.get())) { hosted->openRemoteEditor(); return; }
  if (slot.editor) { slot.editor->setVisible(true); slot.editor->toFront(true); return; }
  auto *editor = slot.plugin->createEditorAndMakeActive();
  if (!editor) editor = new juce::GenericAudioProcessorEditor(*slot.plugin);
  class Window final : public juce::DocumentWindow {
  public:
    Window(const juce::String &name, juce::AudioProcessorEditor *editor)
        : DocumentWindow(name, juce::Colours::black, closeButton) {
      setUsingNativeTitleBar(true);
      setContentOwned(editor, true);
      centreWithSize(editor->getWidth(), editor->getHeight());
      setVisible(true);
    }
    void closeButtonPressed() override { setVisible(false); }
  };
  slot.editor = std::make_unique<Window>("Ayotbi - Track " + juce::String(track + 1), editor);
}

bool TrackPluginRack::refreshLatency() {
  std::array<int, mixerTrackCount> latencies{};
  for (int track = 0; track < mixerTrackCount; ++track)
    if (slots[track].plugin && !slots[track].bypassed) latencies[track] = slots[track].plugin->getLatencySamples();
  if (!mixer.setLatencies(latencies)) {
    lastError = juce::String::fromUTF8("플러그인 지연이 지원 범위 2초를 넘어 재생을 중단했습니다.");
    return false;
  }
  lastError.clear();
  return true;
}

void TrackPluginRack::process(std::array<juce::AudioBuffer<float>, mixerTrackCount> &tracks,
                               juce::AudioBuffer<float> &output, int frames) {
  auto latencyMask = latencyChanges();
  if (latencyMask != 0) {
    changed.fetch_or(latencyMask);
    output.clear(0, frames);
    return;
  }
  for (int track = 0; track < mixerTrackCount; ++track) {
    auto &slot = slots[track];
    if (slot.plugin && !slot.bypassed) {
      juce::AudioBuffer<float> view(tracks[track].getArrayOfWritePointers(), 2, 0, frames);
      midi.clear();
      slot.plugin->processBlock(view, midi);
      if (hostedPluginFailed(slot.plugin.get())) { changed.fetch_or(1u << track); output.clear(0, frames); return; }
    }
  }
  latencyMask = latencyChanges();
  if (latencyMask != 0) {
    changed.fetch_or(latencyMask);
    output.clear(0, frames);
    return;
  }
  StereoMixer::TrackFrame inputs;
  for (int frame = 0; frame < frames; ++frame) {
    for (int track = 0; track < mixerTrackCount; ++track)
      inputs[track] = {tracks[track].getSample(0, frame), tracks[track].getSample(1, frame)};
    const auto mixed = mixer.processFrame(inputs, settings);
    output.setSample(0, frame, mixed[0]);
    output.setSample(1, frame, mixed[1]);
  }
}

bool TrackPluginRack::hasActivePlugins() const {
  for (const auto &slot : slots) if (slot.plugin && !slot.bypassed) return true;
  return false;
}

unsigned TrackPluginRack::latencyChanges() const {
  unsigned mask = 0;
  for (int track = 0; track < mixerTrackCount; ++track) {
    const auto &slot = slots[track];
    const auto reported = slot.plugin && !slot.bypassed ? slot.plugin->getLatencySamples() : 0;
    if (reported != mixer.reportedLatency(track)) mask |= 1u << track;
  }
  return mask;
}

bool TrackPluginRack::latenciesMatch() const { return latencyChanges() == 0; }

double TrackPluginRack::tailSeconds() const {
  double tail = 0;
  for (const auto &slot : slots)
    if (slot.plugin && !slot.bypassed) {
      const auto reported = slot.plugin->getTailLengthSeconds();
      if (!std::isfinite(reported) || reported < 0) return std::numeric_limits<double>::infinity();
      tail = std::max(tail, reported);
    }
  return tail;
}

juce::var TrackPluginRack::snapshot(int reservedMasterSlots) const {
  juce::Array<juce::var> tracks;
  for (int track = 0; track < mixerTrackCount; ++track) {
    const auto &slot = slots[track];
    const auto &mix = settings[track];
    juce::var plugin;
    if (slot.plugin) {
      juce::PluginDescription description;
      slot.plugin->fillInPluginDescription(description);
      juce::Array<juce::var> parameters;
      for (int index = 0; index < slot.plugin->getParameters().size(); ++index) {
        const auto *parameter = slot.plugin->getParameters()[index];
        parameters.add(object({{"index", index}, {"name", parameter->getName(80)}, {"value", parameter->getValue()}}));
      }
      plugin = object({{"name", description.name}, {"manufacturer", description.manufacturerName},
                        {"version", description.version}, {"bypassed", slot.bypassed},
                        {"latencyFrames", slot.plugin->getLatencySamples()}, {"parameters", parameters}});
    }
    tracks.add(object({{"trackIndex", track}, {"gain", mix.gain}, {"pan", mix.pan},
                        {"muted", mix.muted}, {"solo", mix.solo}, {"plugin", plugin},
                        {"compensationFrames", mixer.compensationFrames(track)}}));
  }
  return object({{"tracks", tracks}, {"pluginCount", pluginCount() + reservedMasterSlots},
                  {"legacyMaster", reservedMasterSlots > 0}, {"latencyFrames", mixer.latencyFrames()},
                  {"error", lastError}});
}

juce::var TrackPluginRack::persistentState() const {
  juce::Array<juce::var> tracks;
  for (int track = 0; track < mixerTrackCount; ++track) {
    const auto &slot = slots[track];
    const auto &mix = settings[track];
    juce::var plugin;
    if (slot.plugin) {
      juce::MemoryBlock state;
      const juce::ScopedLock callbackLock(slot.plugin->getCallbackLock());
      slot.plugin->getStateInformation(state);
      plugin = object({{"pluginPath", slot.file.getFullPathName()}, {"pluginState", state.toBase64Encoding()},
                        {"bypassed", slot.bypassed}});
    }
    tracks.add(object({{"gain", mix.gain}, {"pan", mix.pan}, {"muted", mix.muted}, {"solo", mix.solo}, {"plugin", plugin}}));
  }
  return object({{"tracks", tracks}});
}

juce::String TrackPluginRack::restore(const juce::var &state, int reservedMasterSlots) {
  if (!state.isVoid() && (!keys(state, {"tracks"}) || !state["tracks"].isArray() || state["tracks"].size() != mixerTrackCount))
    return juce::String::fromUTF8("저장한 믹서 형식이 잘못됐습니다.");
  std::array<std::unique_ptr<juce::AudioPluginInstance>, mixerTrackCount> replacements;
  std::array<juce::MemoryBlock, mixerTrackCount> states;
  std::array<juce::File, mixerTrackCount> paths;
  StereoMixer::Settings nextSettings;
  int count = reservedMasterSlots;
  for (int track = 0; track < mixerTrackCount; ++track) {
    const auto saved = state.isVoid() ? juce::var() : state["tracks"][track];
    if (!saved.isVoid()) {
      if (!keys(saved, {"gain", "pan", "muted", "solo", "plugin"}) || !validMix(saved))
        return juce::String::fromUTF8("저장한 트랙 값이 잘못됐습니다.");
      nextSettings[track] = decodeMix(saved);
    }
    const auto plugin = saved["plugin"];
    if (plugin.isVoid()) continue;
    if (!keys(plugin, {"pluginPath", "pluginState", "bypassed"}) || !plugin["pluginPath"].isString() ||
        !juce::File::isAbsolutePath(plugin["pluginPath"].toString()) || !plugin["bypassed"].isBool() ||
        !isValidPluginStateEncoding(plugin["pluginState"]) || ++count > 4)
      return juce::String::fromUTF8("플러그인 저장 값 또는 최대 4개 한도를 확인해 주세요.");
    paths[track] = juce::File(plugin["pluginPath"].toString());
    states[track].fromBase64Encoding(plugin["pluginState"].toString());
    if (!slots[track].plugin || slots[track].file != paths[track] || hostedPluginFailed(slots[track].plugin.get())) {
      juce::String error;
      replacements[track] = create(paths[track], error);
      if (!replacements[track]) return error;
      replacements[track]->setStateInformation(states[track].getData(), static_cast<int>(states[track].getSize()));
      if (hostedPluginFailed(replacements[track].get())) return hostedPluginError(replacements[track].get());
      if (replacements[track]->getLatencySamples() > maximumCompensationFrames)
        return juce::String::fromUTF8("저장한 플러그인 지연이 지원 범위를 넘습니다.");
    }
  }
  for (int track = 0; track < mixerTrackCount; ++track) {
    if (paths[track] == juce::File()) remove(track);
    else {
      if (replacements[track]) assign(track, std::move(replacements[track]), paths[track]);
      else slots[track].plugin->setStateInformation(states[track].getData(), static_cast<int>(states[track].getSize()));
      if (hostedPluginFailed(slots[track].plugin.get())) return hostedPluginError(slots[track].plugin.get());
      slots[track].bypassed = static_cast<bool>(state["tracks"][track]["plugin"]["bypassed"]);
    }
  }
  settings = nextSettings;
  if (!refreshLatency()) return lastError;
  changed.store(0);
  return {};
}
} // namespace ayotbi

namespace ayotbi {
bool TrackPluginRack::hostFailed() const noexcept { for (const auto &slot : slots) if (hostedPluginFailed(slot.plugin.get())) return true; return false; }
juce::String TrackPluginRack::hostError() const { for (const auto &slot : slots) { const auto error = hostedPluginError(slot.plugin.get()); if (error.isNotEmpty()) return error; } return {}; }
}

namespace ayotbi { void TrackPluginRack::resetHostQueues() { for (auto &slot : slots) if (slot.plugin && !hostedPluginFailed(slot.plugin.get())) slot.plugin->reset(); } }
