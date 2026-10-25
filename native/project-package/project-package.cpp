#include "project-package.h"
#include "../audio-engine/plugin-state-validation.h"
#include "../assets/asset-metadata.h"
#include "../project-format/project-provenance.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <set>
#include <map>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/syscall.h>
#include <linux/fs.h>
#endif

namespace ayotbi {
namespace {
constexpr juce::int64 MAX_DOCUMENT_BYTES = 64 * 1024 * 1024;
constexpr juce::int64 MAX_MANIFEST_BYTES = 1024 * 1024;
constexpr int MAX_ASSETS = 1024;
juce::var object(std::initializer_list<std::pair<juce::String, juce::var>> fields) {
  auto *value = new juce::DynamicObject();
  for (const auto &[key, entry] : fields)
    value->setProperty(key, entry);
  return juce::var(value);
}
juce::Result fail(const juce::String &message) { return juce::Result::fail(message); }
bool keys(const juce::var &value, std::initializer_list<juce::String> required,
          std::initializer_list<juce::String> optional = {}) {
  const auto *entry = value.getDynamicObject();
  if (!entry)
    return false;
  for (const auto &key : required)
    if (!entry->hasProperty(key))
      return false;
  for (const auto &property : entry->getProperties()) {
    const auto key = property.name.toString();
    if (std::find(required.begin(), required.end(), key) == required.end() &&
        std::find(optional.begin(), optional.end(), key) == optional.end())
      return false;
  }
  return true;
}
bool number(const juce::var &value, double minimum, double maximum, bool whole = false) {
  if (!value.isInt() && !value.isInt64() && !value.isDouble())
    return false;
  const auto numeric = static_cast<double>(value);
  return std::isfinite(numeric) && numeric >= minimum && numeric <= maximum &&
         (!whole || std::floor(numeric) == numeric);
}
bool hash(const juce::String &value) {
  return value.length() == 64 && value.containsOnly("0123456789abcdef");
}
bool assetReference(const juce::var &value) {
  return value.isString() && (value.toString().isEmpty() || hash(value.toString()));
}
bool installedPlugin(const juce::String &path) {
  if (path.isEmpty())
    return true;
  if (!juce::File::isAbsolutePath(path))
    return false;
  const juce::File file(path);
  if (!file.isDirectory() || !file.hasFileExtension("vst3"))
    return false;
  char *canonicalBytes = ::realpath(path.toRawUTF8(), nullptr);
  if (!canonicalBytes)
    return false;
  const juce::File canonical(juce::String::fromUTF8(canonicalBytes));
  std::free(canonicalBytes);
  for (const auto &root : {juce::File("/Library/Audio/Plug-Ins/VST3"),
                           juce::File::getSpecialLocation(juce::File::userHomeDirectory)
                               .getChildFile("Library/Audio/Plug-Ins/VST3")})
    if (canonical.isAChildOf(root))
      return true;
  return false;
}
bool edits(const juce::var &value) {
  if (value.isVoid() || value.isUndefined())
    return true;
  if (!keys(value, {"startFrame", "endFrame", "gain", "reversed", "pitchSemitones",
                     "timeStretch", "fadeInFrames", "fadeOutFrames"}) ||
      !number(value["startFrame"], 0, 48000 * 120, true) ||
      !number(value["endFrame"], 1, 48000 * 120, true) ||
      !number(value["gain"], 0, 1) || !value["reversed"].isBool() ||
      !number(value["pitchSemitones"], -24, 24) || !number(value["timeStretch"], 0.5, 2) ||
      !number(value["fadeInFrames"], 0, 48000 * 240, true) ||
      !number(value["fadeOutFrames"], 0, 48000 * 240, true))
    return false;
  const auto region = static_cast<double>(value["endFrame"]) - static_cast<double>(value["startFrame"]);
  return region > 0 && static_cast<double>(value["fadeInFrames"]) +
                             static_cast<double>(value["fadeOutFrames"]) <=
                         std::llround(region * static_cast<double>(value["timeStretch"]));
}
bool sequence(const juce::var &value) {
  if (!keys(value, {"enabled", "tempoBpm", "pads", "clips"}) ||
      !value["enabled"].isBool() || !number(value["tempoBpm"], 20, 300) ||
      !value["pads"].isArray() || value["pads"].size() != 16 ||
      !value["clips"].isArray() || value["clips"].size() > 128)
    return false;
  for (const auto &pad : *value["pads"].getArray()) {
    if (!keys(pad, {"assetId", "steps"}, {"edits"}) || !assetReference(pad["assetId"]) ||
        !edits(pad["edits"]) || (pad["assetId"].toString().isEmpty() && !pad["edits"].isVoid() && !pad["edits"].isUndefined()) ||
        !pad["steps"].isArray() || pad["steps"].size() != 128)
      return false;
    for (const auto &step : *pad["steps"].getArray())
      if (!number(step, 0, 1) || (pad["assetId"].toString().isEmpty() && static_cast<double>(step) != 0))
        return false;
  }
  std::set<juce::String> clipIds;
  for (const auto &clip : *value["clips"].getArray()) {
    const auto id = clip["clipId"].toString();
    if (!keys(clip, {"clipId", "assetId", "trackIndex", "startTick", "lengthTicks"}, {"edits"}) ||
        !edits(clip["edits"]) ||
        !clip["clipId"].isString() || id.isEmpty() || id.length() > 128 ||
        !id.containsOnly("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") ||
        !clipIds.insert(id).second || !clip["assetId"].isString() || !hash(clip["assetId"].toString()) ||
        !number(clip["trackIndex"], 1, 7, true) || !number(clip["startTick"], 0, 30719, true) ||
        !number(clip["lengthTicks"], 1, 30720, true) ||
        static_cast<double>(clip["startTick"]) + static_cast<double>(clip["lengthTicks"]) > 30720)
      return false;
  }
  return true;
}
bool locks(const juce::var &value, const juce::var &sequenceState) {
  if (!value.isArray() || value.size() > 152)
    return false;
  std::set<juce::String> present;
  for (const auto &lock : *value.getArray()) {
    if (!keys(lock, {"type", "id"}) || !lock["type"].isString() || !lock["id"].isString())
      return false;
    const auto type = lock["type"].toString(), id = lock["id"].toString();
    bool target = type == "track" && id == "sampler";
    if (type == "track")
      for (int index = 1; index <= 7; ++index)
        target = target || id == "audio-" + juce::String(index);
    if (type == "pad")
      for (int index = 0; index < 16; ++index)
        target = target || id == "pad-" + juce::String(index);
    if (type == "clip" && sequenceState["clips"].isArray())
      for (const auto &clip : *sequenceState["clips"].getArray())
        target = target || id == clip["clipId"].toString();
    if (!target || !present.insert(type + ":" + id).second)
      return false;
  }
  return true;
}
bool mixer(const juce::var &value, bool checkPlugins, bool hasMasterPlugin) {
  if (!keys(value, {"tracks"}) || !value["tracks"].isArray() || value["tracks"].size() != 8)
    return false;
  int plugins = hasMasterPlugin ? 1 : 0;
  for (const auto &track : *value["tracks"].getArray()) {
    if (!keys(track, {"gain", "pan", "muted", "solo", "plugin"}) ||
        !number(track["gain"], 0, 1) || !number(track["pan"], -1, 1) ||
        !track["muted"].isBool() || !track["solo"].isBool())
      return false;
    const auto plugin = track["plugin"];
    if (plugin.isVoid()) continue;
    if (++plugins > 4 || !keys(plugin, {"pluginPath", "pluginState", "bypassed"}) ||
        !plugin["pluginPath"].isString() || plugin["pluginPath"].toString().isEmpty() || plugin["pluginPath"].toString().length() > 4096 ||
        !isValidPluginStateEncoding(plugin["pluginState"]) || !plugin["bypassed"].isBool() ||
        (checkPlugins && !installedPlugin(plugin["pluginPath"].toString())))
      return false;
  }
  return true;
}
bool engineState(const juce::var &state, bool checkpoint, bool checkPlugins) {
  if (!keys(state, {"pluginPath", "pluginState", "outputGain", "bypassed"},
            checkpoint ? std::initializer_list<juce::String>{"sampleAssetId", "sampleEdits", "sequence", "locks", "mixer"}
                       : std::initializer_list<juce::String>{"sampleEdits", "sequence", "locks", "mixer"}) ||
      (checkpoint && (!state.hasProperty("sampleAssetId") || !assetReference(state["sampleAssetId"]))) ||
      !state["pluginPath"].isString() || state["pluginPath"].toString().length() > 4096 || !isValidPluginStateEncoding(state["pluginState"]) ||
      !number(state["outputGain"], 0, 1) || !state["bypassed"].isBool() ||
      (state.hasProperty("sampleEdits") && !edits(state["sampleEdits"])) ||
      (state.hasProperty("sequence") && !sequence(state["sequence"])) ||
      (state.hasProperty("locks") && !locks(state["locks"], state["sequence"])) ||
      (state.hasProperty("mixer") && !mixer(state["mixer"], checkPlugins, state["pluginPath"].toString().isNotEmpty())))
    return false;
  const auto path = state["pluginPath"].toString();
  if (path.isEmpty() && state["pluginState"].toString() != "0.")
    return false;
  return !checkPlugins || installedPlugin(path);
}
std::set<juce::String> referencedAssets(const juce::var &document) {
  std::set<juce::String> result;
  const auto add = [&result](const juce::var &id) {
    if (id.toString().isNotEmpty())
      result.insert(id.toString());
  };
  const auto addSequence = [&add](const juce::var &state) {
    if (!state.hasProperty("sequence"))
      return;
    for (const auto &pad : *state["sequence"]["pads"].getArray())
      add(pad["assetId"]);
    for (const auto &clip : *state["sequence"]["clips"].getArray())
      add(clip["assetId"]);
  };
  add(document["sampleAssetId"]);
  addSequence(document["engine"]);
  for (const auto &key : {"undo", "redo"})
    if (const auto *entries = document["history"][key].getArray())
      for (const auto &entry : *entries) {
        add(entry["sampleAssetId"]);
        addSequence(entry);
      }
  return result;
}
bool syncFile(const juce::File &file) {
  const auto descriptor = ::open(file.getFullPathName().toRawUTF8(), O_RDONLY);
  if (descriptor < 0)
    return false;
  const auto synced = ::fsync(descriptor) == 0;
  ::close(descriptor);
  return synced;
}
bool regularFile(const juce::File &file) {
  return file.existsAsFile() && !file.isSymbolicLink();
}
juce::var readJson(const juce::File &file) {
  const auto text = file.loadFileAsString();
  int depth = 0;
  bool quoted = false, escaped = false;
  for (auto cursor = text.getCharPointer(); !cursor.isEmpty(); ++cursor) {
    const auto character = *cursor;
    if (quoted) {
      if (escaped) escaped = false;
      else if (character == '\\') escaped = true;
      else if (character == '"') quoted = false;
    } else if (character == '"') quoted = true;
    else if (character == '{' || character == '[') {
      if (++depth > 64) return {};
    } else if (character == '}' || character == ']') --depth;
  }
  return juce::JSON::parse(text);
}
juce::Result writeJson(const juce::File &file, const juce::var &value) {
  if (!file.replaceWithText(juce::JSON::toString(value, true)))
    return fail(juce::String::fromUTF8("프로젝트 정보를 저장하지 못했습니다."));
  chmod(file.getFullPathName().toRawUTF8(), 0600);
  return syncFile(file) ? juce::Result::ok() : fail(juce::String::fromUTF8("프로젝트 저장을 확인하지 못했습니다."));
}
juce::Result validateWave(const juce::File &file, const juce::String &id, juce::int64 bytes) {
  if (!regularFile(file) || bytes <= 0 || bytes > ProjectPackage::maximumAssetBytes ||
      file.getSize() != bytes || juce::SHA256(file).toHexString() != id)
    return fail(juce::String::fromUTF8("원본 WAV의 크기나 체크섬이 다릅니다."));
  juce::WavAudioFormat format;
  auto stream = file.createInputStream();
  std::unique_ptr<juce::AudioFormatReader> reader(stream ? format.createReaderFor(stream.release(), true) : nullptr);
  if (!reader || reader->sampleRate != 48000 || reader->numChannels < 1 || reader->numChannels > 2 ||
      reader->lengthInSamples <= 0 || reader->lengthInSamples > 48000 * 120)
    return fail(juce::String::fromUTF8("패키지 원본은 48kHz, 모노/스테레오, 120초 이하 WAV여야 합니다."));
  juce::AudioBuffer<float> decoded(2, 8192);
  for (juce::int64 cursor = 0; cursor < reader->lengthInSamples; cursor += decoded.getNumSamples()) {
    const auto count = static_cast<int>(std::min<juce::int64>(decoded.getNumSamples(), reader->lengthInSamples - cursor));
    if (!reader->read(&decoded, 0, count, cursor, true, true))
      return fail(juce::String::fromUTF8("패키지 원본 오디오가 잘렸거나 읽을 수 없습니다."));
    for (unsigned int channel = 0; channel < reader->numChannels; ++channel)
      for (int frame = 0; frame < count; ++frame)
        if (!std::isfinite(decoded.getSample(static_cast<int>(channel), frame)))
          return fail(juce::String::fromUTF8("패키지 원본에 유효하지 않은 오디오 값이 있습니다."));
  }
  return juce::Result::ok();
}
bool cancelled(const std::atomic<bool> *flag) { return flag && flag->load(); }
juce::Result copyEntry(juce::ZipFile &zip, int index, const juce::File &target,
                       const std::atomic<bool> *flag) {
  const auto *entry = zip.getEntry(index);
  std::unique_ptr<juce::InputStream> input(zip.createStreamForEntry(index));
  auto output = target.createOutputStream();
  if (!entry || !input || !output)
    return fail(juce::String::fromUTF8("패키지 파일을 읽지 못했습니다."));
  chmod(target.getFullPathName().toRawUTF8(), 0600);
  char buffer[65536];
  juce::int64 copied = 0;
  while (copied < entry->uncompressedSize) {
    if (cancelled(flag))
      return fail(juce::String::fromUTF8("프로젝트 열기를 취소했습니다."));
    const auto requested = static_cast<int>(std::min<juce::int64>(sizeof(buffer), entry->uncompressedSize - copied));
    const auto count = input->read(buffer, requested);
    if (count <= 0 || !output->write(buffer, static_cast<size_t>(count)))
      return fail(juce::String::fromUTF8("패키지가 잘렸거나 저장 공간이 부족합니다."));
    copied += count;
  }
  char extra;
  if (input->read(&extra, 1) != 0)
    return fail(juce::String::fromUTF8("패키지 항목이 표시된 크기를 넘습니다."));
  output->flush();
  if (output->getStatus().failed())
    return fail(juce::String::fromUTF8("패키지 원본을 저장하지 못했습니다."));
  output.reset();
  return syncFile(target) ? juce::Result::ok() : fail(juce::String::fromUTF8("원본 저장을 확인하지 못했습니다."));
}
juce::Result preflightZip(const juce::File &file, int &expectedEntries, int maximumEntries = MAX_ASSETS + 2) {
  const auto size = file.getSize();
  if (!regularFile(file) || size < 22 || size > ProjectPackage::maximumTotalBytes + MAX_MANIFEST_BYTES)
    return fail(juce::String::fromUTF8("패키지 크기가 허용 범위를 벗어납니다."));
  auto stream = file.createInputStream();
  if (!stream)
    return fail(juce::String::fromUTF8("패키지를 열지 못했습니다."));
  const auto bytes = static_cast<int>(std::min<juce::int64>(size, 65557));
  juce::MemoryBlock ending(static_cast<size_t>(bytes));
  stream->setPosition(size - bytes);
  if (stream->read(ending.getData(), bytes) != bytes)
    return fail(juce::String::fromUTF8("패키지가 잘렸습니다."));
  const auto *data = static_cast<const unsigned char *>(ending.getData());
  for (int offset = bytes - 22; offset >= 0; --offset) {
    if (juce::ByteOrder::littleEndianInt(data + offset) != 0x06054b50)
      continue;
    const auto *header = data + offset;
    if (offset + 22 + juce::ByteOrder::littleEndianShort(header + 20) != bytes)
      continue;
    const auto entries = juce::ByteOrder::littleEndianShort(header + 10);
    const auto centralSize = juce::ByteOrder::littleEndianInt(header + 12);
    const auto centralOffset = juce::ByteOrder::littleEndianInt(header + 16);
    if (juce::ByteOrder::littleEndianShort(header + 4) != 0 ||
        juce::ByteOrder::littleEndianShort(header + 6) != 0 ||
        juce::ByteOrder::littleEndianShort(header + 8) != entries || entries < 2 || entries > maximumEntries ||
        centralSize > 2 * 1024 * 1024 || static_cast<juce::int64>(centralOffset) + centralSize > size - bytes + offset)
      return fail(juce::String::fromUTF8("분할·ZIP64 또는 항목 한도를 넘는 패키지는 지원하지 않습니다."));
    expectedEntries = entries;
    return juce::Result::ok();
  }
  return fail(juce::String::fromUTF8("ZIP 패키지 끝 정보를 읽지 못했습니다."));
}
bool swapDirectories(const juce::File &first, const juce::File &second) {
#if defined(__APPLE__)
  return ::renamex_np(first.getFullPathName().toRawUTF8(), second.getFullPathName().toRawUTF8(), RENAME_SWAP) == 0;
#elif defined(__linux__)
  return ::syscall(SYS_renameat2, AT_FDCWD, first.getFullPathName().toRawUTF8(),
                   AT_FDCWD, second.getFullPathName().toRawUTF8(), RENAME_EXCHANGE) == 0;
#else
  return false;
#endif
}
struct StagingCleanup {
  juce::File directory;
  bool keep = false;
  ~StagingCleanup() { if (!keep) directory.deleteRecursively(); }
};
} // namespace

juce::Result ProjectPackage::validateDocument(const juce::var &document, bool checkInstalledPlugins) {
  if (!keys(document, {"storageVersion", "revision", "sampleAssetId", "engine", "history", "commands"}, {"projectId", "projectProvenance"}) ||
      (document.hasProperty("projectProvenance") && !validProjectProvenance(document["projectProvenance"])) ||
      !document["storageVersion"].isInt() || static_cast<int>(document["storageVersion"]) != 2 ||
      !number(document["revision"], 0, 9007199254740991.0, true) ||
      !assetReference(document["sampleAssetId"]) || !document["commands"].isArray() || document["commands"].size() != 0 ||
      !engineState(document["engine"], false, false) ||
      !keys(document["history"], {"version", "undo", "redo"}) ||
      !document["history"]["version"].isInt() || static_cast<int>(document["history"]["version"]) != 1 ||
      !document["history"]["undo"].isArray() || !document["history"]["redo"].isArray() ||
      document["history"]["undo"].size() + document["history"]["redo"].size() > 128 ||
      juce::JSON::toString(document["history"], true).getNumBytesAsUTF8() > 32 * 1024 * 1024 ||
      juce::JSON::toString(document, true).getNumBytesAsUTF8() > MAX_DOCUMENT_BYTES ||
      (document.hasProperty("projectId") && (!document["projectId"].isString() || document["projectId"].toString().isEmpty() || document["projectId"].toString().length() > 128)))
    return fail(juce::String::fromUTF8("지원하지 않거나 손상된 브리지 백업입니다. 원본을 보존했습니다."));
  for (const auto &key : {"undo", "redo"})
    for (const auto &entry : *document["history"][key].getArray())
      if (!engineState(entry, true, false))
        return fail(juce::String::fromUTF8("이력의 원본·편집·플러그인 상태를 복구할 수 없습니다. 설치된 VST3를 확인해 주세요."));
  if (checkInstalledPlugins) {
    juce::Array<juce::var> states;
    states.add(document["engine"]);
    for (const auto &key : {"undo", "redo"})
      for (const auto &state : *document["history"][key].getArray())
        states.add(state);
    std::set<juce::String> checked;
    for (const auto &state : states) {
      juce::StringArray paths;
      paths.add(state["pluginPath"].toString());
      if (state.hasProperty("mixer"))
        for (const auto &track : *state["mixer"]["tracks"].getArray())
          if (!track["plugin"].isVoid()) paths.add(track["plugin"]["pluginPath"].toString());
      for (const auto &path : paths)
        if (checked.insert(path).second && !installedPlugin(path)) {
          const auto name = juce::File::isAbsolutePath(path) ? juce::File(path).getFileName() : path;
          return fail(juce::String::fromUTF8("필요한 VST3를 표준 설치 폴더에서 찾지 못했습니다: ") + name.substring(0, 255));
        }
    }
  }
  return juce::Result::ok();
}

juce::var ProjectPackage::resolveEngineState(const juce::var &state, const juce::String &assetId,
                                            const juce::File &directory) {
  auto resolved = state.clone();
  auto *fields = resolved.getDynamicObject();
  fields->removeProperty("sampleAssetId");
  fields->setProperty("samplePath", assetId.isEmpty() ? juce::String() : directory.getChildFile("blobs/" + assetId + ".wav").getFullPathName());
  return resolved;
}

juce::Result ProjectPackage::write(const juce::File &destination, const juce::File &directory,
                                  const juce::var &nativeDocument, const std::atomic<bool> *flag) {
  if (!destination.hasFileExtension("ayotbi") || destination.isDirectory())
    return fail(juce::String::fromUTF8(".ayotbi 확장자로 저장해 주세요."));
  auto document = nativeDocument.clone();
  if (auto *fields = document.getDynamicObject())
    fields->setProperty("commands", juce::Array<juce::var>());
  const auto validation = validateDocument(document);
  if (validation.failed())
    return validation;
  const auto references = referencedAssets(document);
  if (references.size() > MAX_ASSETS)
    return fail(juce::String::fromUTF8("패키지 원본 개수 한도를 넘습니다."));
  juce::ZipFile::Builder builder;
  const auto documentText = juce::JSON::toString(document, true);
  const auto documentBytes = documentText.getNumBytesAsUTF8();
  builder.addEntry(std::make_unique<juce::MemoryInputStream>(documentText.toRawUTF8(), documentBytes, true),
                   6, "project.json", juce::Time::getCurrentTime());
  juce::Array<juce::var> assets;
  juce::int64 total = documentBytes, assetBytes = 0;
  for (const auto &id : references) {
    if (cancelled(flag))
      return fail(juce::String::fromUTF8("프로젝트 보관을 취소했습니다."));
    const auto file = directory.getChildFile("blobs/" + id + ".wav");
    const auto checked = validateWave(file, id, file.getSize());
    if (checked.failed())
      return checked;
    total += file.getSize();
    assetBytes += file.getSize();
    if (total > maximumTotalBytes || assetBytes > 512 * 1024 * 1024)
      return fail(juce::String::fromUTF8("프로젝트 패키지 크기 한도를 넘습니다."));
    const auto metadata = juce::JSON::parse(directory.getChildFile("asset-metadata/" + id + ".json"));
    const auto label = metadata["name"].toString();
    const auto name = label.isNotEmpty() && label.length() <= 255 && !label.containsAnyOf("/\\\r\n") ? label : juce::String("sample.wav");
    auto info = object({{"sourceBpm", metadata["sourceBpm"]}, {"rights", metadata.hasProperty("rights") ? metadata["rights"] : emptyAssetMetadata()["rights"]}});
    if (!validAssetMetadataValue(info)) return fail("Invalid local asset metadata");
    assets.add(object({{"id", id}, {"name", name}, {"byteLength", file.getSize()}, {"metadata", info}}));
    builder.addFile(file, 0, "blobs/" + id + ".wav");
  }
  const auto manifest = object({{"format", "ayotbi.bridge-backup"}, {"schemaVersion", 2},
                                 {"nativeStorageVersion", 2},
                                 {"project", object({{"sha256", juce::SHA256(documentText.toRawUTF8(), documentBytes).toHexString()},
                                                       {"byteLength", static_cast<juce::int64>(documentBytes)}})},
                                 {"assets", assets}});
  const auto manifestText = juce::JSON::toString(manifest, true);
  builder.addEntry(std::make_unique<juce::MemoryInputStream>(manifestText.toRawUTF8(), manifestText.getNumBytesAsUTF8(), true),
                   6, "manifest.json", juce::Time::getCurrentTime());
  juce::TemporaryFile temporary(destination, juce::TemporaryFile::useHiddenFile);
  auto output = temporary.getFile().createOutputStream();
  if (!output)
    return fail(juce::String::fromUTF8("프로젝트 임시 파일을 만들지 못했습니다."));
  chmod(temporary.getFile().getFullPathName().toRawUTF8(), 0600);
  const auto written = builder.writeToStream(*output, nullptr);
  output->flush();
  const auto writeOk = written && output->getStatus().wasOk();
  output.reset();
  if (!writeOk || cancelled(flag) || !syncFile(temporary.getFile()))
    return fail(juce::String::fromUTF8("프로젝트 보관에 실패했습니다. 기존 파일은 보존됩니다."));
  PreparedProjectPackage verified;
  const auto readBack = prepare(temporary.getFile(), destination.getParentDirectory(), verified, flag);
  if (readBack.failed())
    return readBack;
  verified.stagingDirectory.deleteRecursively();
  if (cancelled(flag) || std::rename(temporary.getFile().getFullPathName().toRawUTF8(), destination.getFullPathName().toRawUTF8()) != 0)
    return fail(juce::String::fromUTF8("프로젝트 교체에 실패했습니다. 기존 파일은 보존됩니다."));
  return juce::Result::ok();
}

juce::Result ProjectPackage::prepare(const juce::File &archive, const juce::File &stagingParent,
                                    PreparedProjectPackage &prepared, const std::atomic<bool> *flag) {
  prepared = {};
  int expectedEntries = 0;
  const auto zipValidation = preflightZip(archive, expectedEntries);
  if (zipValidation.failed())
    return zipValidation;
  juce::ZipFile zip(archive);
  if (zip.getNumEntries() != expectedEntries)
    return fail(juce::String::fromUTF8("패키지 항목 개수가 일치하지 않습니다."));
  std::map<juce::String, int> entries;
  juce::int64 total = 0;
  for (int index = 0; index < zip.getNumEntries(); ++index) {
    const auto *entry = zip.getEntry(index);
    const auto name = entry->filename;
    const auto assetId = name.startsWith("blobs/") && name.endsWith(".wav")
                             ? name.substring(6, name.length() - 4) : juce::String();
    const auto limit = name == "manifest.json" ? MAX_MANIFEST_BYTES
                     : name == "project.json" ? MAX_DOCUMENT_BYTES : maximumAssetBytes;
    const auto mode = (entry->externalFileAttributes >> 16) & S_IFMT;
    if ((name != "manifest.json" && name != "project.json" && !hash(assetId)) ||
        name.length() > 80 || entry->isSymbolicLink || (mode != 0 && mode != S_IFREG) ||
        (entry->externalFileAttributes & 0x10) != 0 || entry->uncompressedSize <= 0 ||
        entry->uncompressedSize > limit || !entries.emplace(name, index).second)
      return fail(juce::String::fromUTF8("경로·링크·중복·크기가 잘못된 패키지 항목입니다."));
    total += entry->uncompressedSize;
    if (total > maximumTotalBytes)
      return fail(juce::String::fromUTF8("패키지를 풀면 허용 크기를 넘습니다."));
  }
  if (!entries.contains("manifest.json") || !entries.contains("project.json") ||
      !stagingParent.isDirectory())
    return fail(juce::String::fromUTF8("패키지 정보나 복구 폴더가 없습니다."));
  const auto staging = stagingParent.getChildFile(".ayotbi-open-" + juce::Uuid().toString());
  if (staging.exists() || staging.createDirectory().failed())
    return fail(juce::String::fromUTF8("프로젝트 검증 공간을 만들지 못했습니다."));
  chmod(staging.getFullPathName().toRawUTF8(), 0700);
  StagingCleanup cleanup{staging};
  const auto manifestFile = staging.getChildFile("manifest.json");
  auto copied = copyEntry(zip, entries.at("manifest.json"), manifestFile, flag);
  if (copied.failed())
    return copied;
  const auto manifest = readJson(manifestFile);
  if (!keys(manifest, {"format", "schemaVersion", "nativeStorageVersion", "project", "assets"}) ||
      manifest["format"].toString() != "ayotbi.bridge-backup" ||
      !manifest["schemaVersion"].isInt() || (static_cast<int>(manifest["schemaVersion"]) != 1 && static_cast<int>(manifest["schemaVersion"]) != 2) ||
      !manifest["nativeStorageVersion"].isInt() || static_cast<int>(manifest["nativeStorageVersion"]) != 2 ||
      !keys(manifest["project"], {"sha256", "byteLength"}) ||
      !manifest["project"]["sha256"].isString() || !hash(manifest["project"]["sha256"].toString()) ||
      !number(manifest["project"]["byteLength"], 1, MAX_DOCUMENT_BYTES, true) ||
      !manifest["assets"].isArray() || manifest["assets"].size() > MAX_ASSETS ||
      zip.getNumEntries() != manifest["assets"].size() + 2)
    return fail(juce::String::fromUTF8("지원하지 않는 프로젝트 패키지 형식입니다."));
  const auto projectFile = staging.getChildFile("project.json");
  if (zip.getEntry(entries.at("project.json"))->uncompressedSize != static_cast<juce::int64>(manifest["project"]["byteLength"]))
    return fail(juce::String::fromUTF8("프로젝트 정보의 크기가 다릅니다."));
  copied = copyEntry(zip, entries.at("project.json"), projectFile, flag);
  if (copied.failed())
    return copied;
  if (juce::SHA256(projectFile).toHexString() != manifest["project"]["sha256"].toString())
    return fail(juce::String::fromUTF8("프로젝트 정보의 체크섬이 다릅니다."));
  const auto document = readJson(projectFile);
  const auto validation = validateDocument(document);
  if (validation.failed())
    return validation;
  const auto references = referencedAssets(document);
  if (references.size() != static_cast<size_t>(manifest["assets"].size()))
    return fail(juce::String::fromUTF8("패키지 원본 참조가 일치하지 않습니다."));
  for (const auto &folderName : {"blobs", "asset-metadata", "uploads"}) {
    const auto folder = staging.getChildFile(folderName);
    if (folder.createDirectory().failed())
      return fail(juce::String::fromUTF8("원본 복구 공간을 만들지 못했습니다."));
    chmod(folder.getFullPathName().toRawUTF8(), 0700);
  }
  std::set<juce::String> restored;
  std::map<juce::String, juce::int64> lengths;
  juce::int64 assetBytes = 0;
  for (const auto &asset : *manifest["assets"].getArray()) {
    const auto id = asset["id"].toString(), name = asset["name"].toString();
    const bool metadataVersion = static_cast<int>(manifest["schemaVersion"]) == 2;
    const auto info = metadataVersion ? asset["metadata"] : emptyAssetMetadata();
    if (!(metadataVersion ? keys(asset, {"id", "name", "byteLength", "metadata"}) : keys(asset, {"id", "name", "byteLength"})) || !validAssetMetadataValue(info) || !asset["id"].isString() || !hash(id) ||
        !asset["name"].isString() || name.isEmpty() || name.length() > 255 || name.containsAnyOf("/\\\r\n") ||
        !number(asset["byteLength"], 1, maximumAssetBytes, true) || !references.contains(id) ||
        !restored.insert(id).second || !entries.contains("blobs/" + id + ".wav") ||
        zip.getEntry(entries.at("blobs/" + id + ".wav"))->uncompressedSize != static_cast<juce::int64>(asset["byteLength"]))
      return fail(juce::String::fromUTF8("원본 목록의 이름·해시·크기가 잘못됐습니다."));
    assetBytes += static_cast<juce::int64>(asset["byteLength"]);
    if (assetBytes > 512 * 1024 * 1024)
      return fail(juce::String::fromUTF8("프로젝트 원본 보관 한도 512MB를 넘습니다."));
    const auto file = staging.getChildFile("blobs/" + id + ".wav");
    copied = copyEntry(zip, entries.at("blobs/" + id + ".wav"), file, flag);
    if (copied.failed())
      return copied;
    const auto checked = validateWave(file, id, static_cast<juce::int64>(asset["byteLength"]));
    if (checked.failed())
      return checked;
    juce::WavAudioFormat wave;
    std::unique_ptr<juce::AudioFormatReader> reader(wave.createReaderFor(file.createInputStream().release(), true));
    lengths[id] = reader->lengthInSamples;
    const auto metadataResult = writeJson(staging.getChildFile("asset-metadata/" + id + ".json"), object({{"name", name}, {"sourceBpm", info["sourceBpm"]}, {"rights", info["rights"]}}));
    if (metadataResult.failed())
      return metadataResult;
  }
  const auto validEdits = [&lengths](const juce::var &value, const juce::String &assetId) {
    return value.isVoid() || value.isUndefined() || (assetId.isNotEmpty() && lengths.contains(assetId) &&
           static_cast<juce::int64>(value["endFrame"]) <= lengths.at(assetId));
  };
  const auto validRegion = [&validEdits](const juce::var &state, const juce::String &assetId) {
    if (!validEdits(state["sampleEdits"], assetId)) return false;
    if (state["sequence"].isObject())
      for (const auto &group : {"pads", "clips"})
        for (const auto &region : *state["sequence"][group].getArray())
          if (!validEdits(region["edits"], region["assetId"].toString())) return false;
    return true;
  };
  if (!validRegion(document["engine"], document["sampleAssetId"].toString()))
    return fail(juce::String::fromUTF8("샘플 편집 범위가 원본 길이를 넘습니다."));
  for (const auto &key : {"undo", "redo"})
    for (const auto &state : *document["history"][key].getArray())
      if (!validRegion(state, state["sampleAssetId"].toString()))
        return fail(juce::String::fromUTF8("편집 이력의 범위가 원본 길이를 넘습니다."));
  manifestFile.deleteFile();
  if (cancelled(flag) || !syncFile(staging.getChildFile("blobs")) ||
      !syncFile(staging.getChildFile("asset-metadata")) || !syncFile(staging))
    return fail(juce::String::fromUTF8("프로젝트 복구 준비를 마치지 못했습니다."));
  prepared = {staging, document};
  cleanup.keep = true;
  return juce::Result::ok();
}

juce::Result ProjectPackage::install(const juce::File &active, const PreparedProjectPackage &prepared,
                                    juce::File &backup) {
  backup = juce::File();
  const auto staging = prepared.stagingDirectory;
  if (!active.isDirectory() || active.isSymbolicLink() || !staging.isDirectory() || staging.isSymbolicLink() ||
      staging.getParentDirectory() != active.getParentDirectory() || staging == active)
    return fail(juce::String::fromUTF8("같은 디스크의 검증된 복구 폴더가 필요합니다."));
  if (!syncFile(staging) || !swapDirectories(active, staging))
    return fail(juce::String::fromUTF8("프로젝트 폴더를 원자적으로 교체하지 못했습니다. 기존 프로젝트는 보존됩니다."));
  // After the atomic exchange, staging contains the complete previous project.
  const auto previous = active.getSiblingFile(active.getFileName() + ".before-open-" + juce::Uuid().toString());
  backup = std::rename(staging.getFullPathName().toRawUTF8(), previous.getFullPathName().toRawUTF8()) == 0
               ? previous : staging;
  syncFile(active.getParentDirectory());
  return juce::Result::ok();
}

juce::Result ProjectPackage::rollback(const juce::File &active, const juce::File &backup) {
  if (!backup.isDirectory() || backup.isSymbolicLink() || active.getParentDirectory() != backup.getParentDirectory())
    return fail(juce::String::fromUTF8("이전 프로젝트 백업을 찾지 못했습니다."));
  if (!swapDirectories(active, backup))
    return fail(juce::String::fromUTF8("이전 프로젝트 복원에 실패했습니다. 백업은 보존돼 있습니다."));
  backup.deleteRecursively();
  syncFile(active.getParentDirectory());
  return juce::Result::ok();
}

juce::var ProjectPackage::readCheckedJson(const juce::File &file) { return readJson(file); }
juce::Result ProjectPackage::extractContentArchive(const juce::File &archive, const juce::File &parent,
                                                   juce::File &staging, const std::atomic<bool> *flag) {
  staging = juce::File();
  int count = 0;
  auto result = preflightZip(archive, count, 2048);
  if (result.failed()) return result;
  juce::ZipFile zip(archive);
  if (zip.getNumEntries() != count) return fail("Archive entry count differs");
  std::set<juce::String> names;
  juce::int64 total = 0;
  for (int index = 0; index < count; ++index) {
    const auto *entry = zip.getEntry(index);
    const auto name = entry->filename;
    const bool blob = name.startsWith("blobs/") && hash(name.substring(6));
    const auto limit = name == "history.json" ? 32 * 1024 * 1024 : 64 * 1024 * 1024;
    if ((!blob && name != "project.json" && name != "history.json") || entry->isSymbolicLink ||
        (entry->externalFileAttributes & 0x10) != 0 || (((entry->externalFileAttributes >> 16) & S_IFMT) != 0 && ((entry->externalFileAttributes >> 16) & S_IFMT) != S_IFREG) || !names.insert(name).second || entry->uncompressedSize <= 0 || entry->uncompressedSize > limit ||
        (total += entry->uncompressedSize) > maximumTotalBytes)
      return fail("Invalid content archive entry");
  }
  if (!names.contains("project.json") || !names.contains("history.json")) return fail("Missing project documents");
  const auto folder = parent.getNonexistentChildFile(".ayotbi-content-" + juce::Uuid().toString(), "", false);
  if (folder.createDirectory().failed() || folder.getChildFile("blobs").createDirectory().failed()) return fail("Cannot create staging folder");
  chmod(folder.getFullPathName().toRawUTF8(), 0700);
  chmod(folder.getChildFile("blobs").getFullPathName().toRawUTF8(), 0700);
  StagingCleanup cleanup{folder};
  for (int index = 0; index < count; ++index) {
    result = copyEntry(zip, index, folder.getChildFile(zip.getEntry(index)->filename), flag);
    if (result.failed()) return result;
  }
  cleanup.keep = true;
  staging = folder;
  return juce::Result::ok();
}
juce::Result ProjectPackage::createContentArchive(const juce::File &file, const juce::File &staging) {
  juce::ZipFile::Builder builder;
  juce::int64 total = 0;
  const auto entries = staging.findChildFiles(juce::File::findFiles, true);
  if (entries.size() < 2 || entries.size() > 2048) return fail("Invalid content archive size");
  for (const auto &entry : entries) {
    const auto name = entry.getRelativePathFrom(staging);
    if (!regularFile(entry) || (name != "project.json" && name != "history.json" &&
        !(name.startsWith("blobs/") && hash(name.substring(6)))) ||
        entry.getSize() <= 0 || entry.getSize() > 64 * 1024 * 1024 || (total += entry.getSize()) > maximumTotalBytes)
      return fail("Invalid content archive file");
    builder.addFile(entry, name.startsWith("blobs/") ? 0 : 6, name);
  }
  auto output = file.createOutputStream();
  if (!output) return fail("Cannot create archive");
  chmod(file.getFullPathName().toRawUTF8(), 0600);
  const bool written = builder.writeToStream(*output, nullptr);
  output->flush();
  const bool ok = written && output->getStatus().wasOk();
  output.reset();
  return ok && syncFile(file) ? juce::Result::ok() : fail("Cannot save archive");
}
} // namespace ayotbi
