#include "project-package.h"
#include <iostream>
#include <stdexcept>

namespace {
void require(bool value, const char *message) {
  if (!value)
    throw std::runtime_error(message);
}
juce::var object(std::initializer_list<std::pair<juce::String, juce::var>> fields) {
  auto *value = new juce::DynamicObject();
  for (const auto &[key, entry] : fields)
    value->setProperty(key, entry);
  return juce::var(value);
}
juce::var checkpoint(const juce::String &id = {}) {
  return object({{"sampleAssetId", id}, {"pluginPath", ""}, {"pluginState", "0."},
                  {"outputGain", 0.5}, {"bypassed", false}});
}
juce::var document(const juce::String &id = {}) {
  auto state = checkpoint();
  state.getDynamicObject()->removeProperty("sampleAssetId");
  juce::Array<juce::var> pads, clips, tracks, locks;
  for (int index = 0; index < 16; ++index) {
    juce::Array<juce::var> steps;
    for (int step = 0; step < 128; ++step)
      steps.add(index == 0 && step == 0 && id.isNotEmpty() ? 0.75 : 0.0);
    pads.add(object({{"assetId", index == 0 ? id : juce::String()}, {"steps", steps}}));
  }
  if (id.isNotEmpty()) {
    clips.add(object({{"clipId", "clip-1"}, {"assetId", id}, {"trackIndex", 1}, {"startTick", 0}, {"lengthTicks", 960}}));
    locks.add(object({{"type", "clip"}, {"id", "clip-1"}}));
  }
  for (int index = 0; index < 8; ++index)
    tracks.add(object({{"gain", 0.7}, {"pan", 0.0}, {"muted", false}, {"solo", false}, {"plugin", juce::var()}}));
  state.getDynamicObject()->setProperty("sequence", object({{"enabled", true}, {"tempoBpm", 120}, {"pads", pads}, {"clips", clips}}));
  state.getDynamicObject()->setProperty("locks", locks);
  state.getDynamicObject()->setProperty("mixer", object({{"tracks", tracks}}));
  juce::Array<juce::var> undo;
  undo.add(checkpoint(id));
  return object({{"storageVersion", 2}, {"revision", 12}, {"sampleAssetId", id}, {"engine", state},
                  {"history", object({{"version", 1}, {"undo", undo}, {"redo", juce::Array<juce::var>()}})},
                  {"commands", juce::Array<juce::var>()}});
}
juce::String makeAsset(const juce::File &directory) {
  directory.getChildFile("blobs").createDirectory();
  directory.getChildFile("asset-metadata").createDirectory();
  const auto sample = directory.getChildFile("sample.wav");
  juce::WavAudioFormat wav;
  std::unique_ptr<juce::OutputStream> stream = sample.createOutputStream();
  auto writer = wav.createWriterFor(stream, juce::AudioFormatWriterOptions()
                                                .withSampleRate(48000).withNumChannels(2).withBitsPerSample(24));
  juce::AudioBuffer<float> audio(2, 48);
  audio.clear();
  audio.setSample(0, 5, 0.5f);
  require(writer && writer->writeFromAudioSampleBuffer(audio, 0, 48), "create WAV fixture");
  writer.reset();
  const auto id = juce::SHA256(sample).toHexString();
  require(sample.moveFileTo(directory.getChildFile("blobs/" + id + ".wav")), "move fixture blob");
  directory.getChildFile("asset-metadata/" + id + ".json").replaceWithText("{\"name\":\"original.wav\"}");
  return id;
}
void rebuild(const juce::File &source, const juce::File &destination,
             const juce::String &replaceName = {}, const juce::String &replacement = {},
             const juce::String &extraName = {}) {
  juce::ZipFile zip(source);
  juce::ZipFile::Builder builder;
  for (int index = 0; index < zip.getNumEntries(); ++index) {
    const auto name = zip.getEntry(index)->filename;
    if (name == replaceName)
      builder.addEntry(std::make_unique<juce::MemoryInputStream>(replacement.toRawUTF8(), replacement.getNumBytesAsUTF8(), true), 0, name, {});
    else
      builder.addEntry(std::unique_ptr<juce::InputStream>(zip.createStreamForEntry(index)), 0, name, {});
  }
  if (extraName.isNotEmpty())
    builder.addEntry(std::make_unique<juce::MemoryInputStream>("unexpected", 10, true), 0, extraName, {});
  auto output = destination.createOutputStream();
  require(output && builder.writeToStream(*output, nullptr), "build corrupted archive fixture");
}
juce::var readEntry(const juce::File &archive, const juce::String &name) {
  juce::ZipFile zip(archive);
  std::unique_ptr<juce::InputStream> stream(zip.createStreamForEntry(zip.getIndexOfFileName(name)));
  require(stream != nullptr, "archive entry exists");
  return juce::JSON::parse(stream->readEntireStreamAsString());
}
void tests(const juce::File &folder) {
  const auto active = folder.getChildFile("active");
  active.createDirectory();
  const auto id = makeAsset(active);
  const auto package = folder.getChildFile("roundtrip.ayotbi");
  auto native = document(id);
  juce::Array<juce::var> commands;
  commands.add(object({{"body", "sensitive command history"}}));
  native.getDynamicObject()->setProperty("commands", commands);
  active.getChildFile("pairing.json").replaceWithText("never export this pairing code");
  require(ayotbi::ProjectPackage::write(package, active, native).wasOk(), "create valid portable backup");
  auto packed = readEntry(package, "project.json");
  require(packed["commands"].isArray() && packed["commands"].size() == 0, "command identities excluded from archive");
  {
    auto legacyManifest = readEntry(package, "manifest.json");
    legacyManifest.getDynamicObject()->setProperty("schemaVersion", 1);
    for (auto &entry : *legacyManifest["assets"].getArray()) entry.getDynamicObject()->removeProperty("metadata");
    const auto legacyFile = folder.getChildFile("legacy-v1.ayotbi");
    rebuild(package, legacyFile, "manifest.json", juce::JSON::toString(legacyManifest));
    ayotbi::PreparedProjectPackage legacyPrepared;
    require(ayotbi::ProjectPackage::prepare(legacyFile, folder, legacyPrepared).wasOk(), "original private-backup v1 remains readable");
    require(juce::JSON::parse(legacyPrepared.stagingDirectory.getChildFile("asset-metadata/" + id + ".json"))["rights"]["basis"].toString() == "unknown", "legacy missing rights explicitly remain unknown");
    legacyPrepared.stagingDirectory.deleteRecursively();
  }
  juce::ZipFile zip(package);
  require(zip.getNumEntries() == 3 && zip.getIndexOfFileName("pairing.json") < 0, "only manifest project and referenced blob exported");
  {
    const auto edited = folder.getChildFile("edited-active");
    edited.createDirectory();
    const auto editedId = makeAsset(edited);
    auto editedDocument = document(editedId);
    const auto region = object({{"startFrame", 2}, {"endFrame", 40}, {"gain", 0.5},
      {"reversed", true}, {"pitchSemitones", 7.0}, {"timeStretch", 1.5},
      {"fadeInFrames", 2}, {"fadeOutFrames", 3}});
    auto &state = editedDocument["engine"];
    state["sequence"]["pads"].getArray()->getReference(0).getDynamicObject()->setProperty("edits", region);
    state["sequence"]["clips"].getArray()->getReference(0).getDynamicObject()->setProperty("edits", region);
    editedDocument["history"]["undo"].getArray()->getReference(0).getDynamicObject()->setProperty("sequence", state["sequence"].clone());
    const auto file = folder.getChildFile("edited.ayotbi");
    require(ayotbi::ProjectPackage::write(file, edited, editedDocument).wasOk(), "write independent edited pad and clip regions");
    ayotbi::PreparedProjectPackage prepared;
    require(ayotbi::ProjectPackage::prepare(file, folder, prepared).wasOk(), "reopen edited region backup");
    require(prepared.document["engine"]["sequence"]["pads"][0]["edits"]["pitchSemitones"] == juce::var(7.0) &&
      prepared.document["history"]["undo"][0]["sequence"]["clips"][0]["edits"]["reversed"] == juce::var(true),
      "current and history region edits preserved");
    prepared.stagingDirectory.deleteRecursively();
    const auto before = juce::SHA256(file).toHexString();
    state["sequence"]["pads"].getArray()->getReference(0)["edits"].getDynamicObject()->setProperty("endFrame", 49);
    require(ayotbi::ProjectPackage::write(file, edited, editedDocument).failed() && juce::SHA256(file).toHexString() == before,
      "edited region beyond actual source rejected and existing package preserved");
  }
  {
    const auto other = folder.getChildFile("other");
    other.createDirectory();
    require(active.deleteRecursively(), "remove original project folder");
    ayotbi::PreparedProjectPackage prepared;
    const auto result = ayotbi::ProjectPackage::prepare(package, other, prepared);
    require(result.wasOk(), "reopen without original project folder");
    require(prepared.document["revision"] == juce::var(12), "checkpoint revision preserved in backup");
    require(juce::SHA256(prepared.stagingDirectory.getChildFile("blobs/" + id + ".wav")).toHexString() == id,
            "asset bytes preserved after reopen elsewhere");
    require(juce::JSON::parse(prepared.stagingDirectory.getChildFile("asset-metadata/" + id + ".json"))["name"].toString() == "original.wav",
            "original display name preserved");
    prepared.stagingDirectory.deleteRecursively();
  }
  {
    for (const auto &badName : {"../escape", "/absolute.wav", "blobs/../../escape", "blobs/not-a-hash.wav", "project.json"}) {
      const auto bad = folder.getChildFile("bad.ayotbi");
      rebuild(package, bad, {}, {}, badName);
      ayotbi::PreparedProjectPackage prepared;
      require(ayotbi::ProjectPackage::prepare(bad, folder, prepared).failed() && prepared.stagingDirectory == juce::File(),
              "unsafe paths and duplicate entries rejected without staging leak");
    }
  }
  {
    const auto bad = folder.getChildFile("bad.ayotbi");
    rebuild(package, bad, "project.json", "{\"tampered\":true}");
    ayotbi::PreparedProjectPackage prepared;
    require(ayotbi::ProjectPackage::prepare(bad, folder, prepared).failed(), "changed project bytes rejected");
    auto manifest = readEntry(package, "manifest.json");
    manifest.getDynamicObject()->setProperty("schemaVersion", 99);
    rebuild(package, bad, "manifest.json", juce::JSON::toString(manifest));
    require(ayotbi::ProjectPackage::prepare(bad, folder, prepared).failed(), "unknown format version rejected");
  }
  {
    const auto bad = folder.getChildFile("bomb.ayotbi");
    juce::MemoryBlock bytes;
    require(package.loadFileAsData(bytes), "read ZIP for bomb metadata test");
    auto *data = static_cast<unsigned char *>(bytes.getData());
    for (size_t index = 0; index + 46 < bytes.getSize(); ++index)
      if (juce::ByteOrder::littleEndianInt(data + index) == 0x02014b50) {
        data[index + 24] = 0xff; data[index + 25] = 0xff;
        data[index + 26] = 0xff; data[index + 27] = 0x7f;
        break;
      }
    require(bad.replaceWithData(bytes.getData(), bytes.getSize()), "write bomb metadata fixture");
    ayotbi::PreparedProjectPackage prepared;
    require(ayotbi::ProjectPackage::prepare(bad, folder, prepared).failed(), "oversized uncompressed entry rejected before inflation");
  }
  {
    const auto bad = folder.getChildFile("symlink.ayotbi");
    juce::MemoryBlock bytes;
    require(package.loadFileAsData(bytes), "read ZIP for symlink test");
    auto *data = static_cast<unsigned char *>(bytes.getData());
    for (size_t index = 0; index + 46 < bytes.getSize(); ++index)
      if (juce::ByteOrder::littleEndianInt(data + index) == 0x02014b50) {
        data[index + 40] = 0xff; data[index + 41] = 0xa1;
        break;
      }
    require(bad.replaceWithData(bytes.getData(), bytes.getSize()), "write symlink fixture");
    ayotbi::PreparedProjectPackage prepared;
    require(ayotbi::ProjectPackage::prepare(bad, folder, prepared).failed(), "symlink entry rejected");
    juce::String deep;
    for (int depth = 0; depth < 1000; ++depth) deep += "[";
    for (int depth = 0; depth < 1000; ++depth) deep += "]";
    rebuild(package, bad, "manifest.json", deep);
    require(ayotbi::ProjectPackage::prepare(bad, folder, prepared).failed(), "deep JSON rejected before recursive parse");
  }
  {
    auto invalid = document();
    invalid["engine"].getDynamicObject()->setProperty("pluginState", "2000000000.");
    require(ayotbi::ProjectPackage::validateDocument(invalid, false).failed(), "huge plugin-state allocation prefix rejected");
    invalid = document();
    invalid["engine"].getDynamicObject()->setProperty("samplePath", "/private/arbitrary.wav");
    require(ayotbi::ProjectPackage::validateDocument(invalid, false).failed(), "arbitrary sample paths rejected");
    invalid = document();
    invalid["engine"].getDynamicObject()->setProperty("pluginPath", "/private/missing.vst3");
    require(ayotbi::ProjectPackage::validateDocument(invalid).failed(), "missing or unapproved plugin reference rejected");
    invalid = document();
    invalid["history"]["undo"].getArray()->getReference(0).getDynamicObject()->setProperty("unknownField", true);
    require(ayotbi::ProjectPackage::validateDocument(invalid, false).failed(), "unknown checkpoint fields rejected");
  }
  {
    const auto destination = folder.getChildFile("preserve.ayotbi");
    destination.replaceWithText("existing backup bytes");
    require(ayotbi::ProjectPackage::write(destination, folder, document(id)).failed() &&
            destination.loadFileAsString() == "existing backup bytes", "missing asset cannot overwrite backup");
    std::atomic<bool> cancelled{true};
    ayotbi::PreparedProjectPackage prepared;
    require(ayotbi::ProjectPackage::prepare(package, folder, prepared, &cancelled).failed(), "cancelled import leaves no staging");
  }
  {
    active.createDirectory();
    active.getChildFile("original.json").replaceWithText("preserve active bytes");
    ayotbi::PreparedProjectPackage prepared;
    require(ayotbi::ProjectPackage::prepare(package, folder, prepared).wasOk(), "prepare atomic installation");
    juce::File backup;
    require(ayotbi::ProjectPackage::install(active, prepared, backup).wasOk(), "atomic directory exchange succeeds");
    require(active.getChildFile("project.json").existsAsFile() && backup.getChildFile("original.json").loadFileAsString() == "preserve active bytes",
            "whole previous project retained as private backup");
    require(ayotbi::ProjectPackage::rollback(active, backup).wasOk() &&
            active.getChildFile("original.json").loadFileAsString() == "preserve active bytes", "failed engine restore can roll disk back atomically");
    prepared = {};
    require(ayotbi::ProjectPackage::install(active, prepared, backup).failed() &&
            active.getChildFile("original.json").loadFileAsString() == "preserve active bytes", "invalid staging preserves current project");
  }
  require(folder.findChildFiles(juce::File::findDirectories, false, ".ayotbi-open-*").isEmpty(), "all staging workspaces cleaned");
}
} // namespace

int main() {
  const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory)
                          .getNonexistentChildFile("ayotbi-package-tests", "", false);
  folder.createDirectory();
  int status = 0;
  try {
    tests(folder);
    std::cout << "Project backup roundtrip, corruption, limits and atomic rollback passed\n";
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    status = 1;
  }
  folder.deleteRecursively();
  return status;
}
