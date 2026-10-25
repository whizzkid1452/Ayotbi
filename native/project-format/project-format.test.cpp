#include "project-format.h"
#include "../assets/asset-metadata.h"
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
  return object({{"sampleAssetId", id},
                 {"pluginPath", ""},
                 {"pluginState", "0."},
                 {"outputGain", 0.5},
                 {"bypassed", false}});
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
    clips.add(object({{"clipId", "clip-1"},
                      {"assetId", id},
                      {"trackIndex", 1},
                      {"startTick", 0},
                      {"lengthTicks", 960}}));
    locks.add(object({{"type", "clip"}, {"id", "clip-1"}}));
  }
  for (int index = 0; index < 8; ++index)
    tracks.add(object(
        {{"gain", 0.7}, {"pan", 0.0}, {"muted", false}, {"solo", false}, {"plugin", juce::var()}}));
  state.getDynamicObject()->setProperty(
      "sequence", object({{"enabled", true}, {"tempoBpm", 120}, {"pads", pads}, {"clips", clips}}));
  state.getDynamicObject()->setProperty("locks", locks);
  state.getDynamicObject()->setProperty("mixer", object({{"tracks", tracks}}));
  juce::Array<juce::var> undo;
  undo.add(checkpoint(id));
  return object(
      {{"storageVersion", 2},
       {"revision", 12},
       {"sampleAssetId", id},
       {"engine", state},
       {"history", object({{"version", 1}, {"undo", undo}, {"redo", juce::Array<juce::var>()}})},
       {"commands", juce::Array<juce::var>()}});
}
juce::String makeAsset(const juce::File &directory, float amplitude = 0.5f) {
  directory.getChildFile("blobs").createDirectory();
  directory.getChildFile("asset-metadata").createDirectory();
  const auto sample = directory.getChildFile("sample.wav");
  juce::WavAudioFormat wav;
  std::unique_ptr<juce::OutputStream> stream = sample.createOutputStream();
  auto writer = wav.createWriterFor(
      stream,
      juce::AudioFormatWriterOptions().withSampleRate(48000).withNumChannels(2).withBitsPerSample(
          24));
  juce::AudioBuffer<float> audio(2, 48);
  audio.clear();
  audio.setSample(0, 5, amplitude);
  require(writer && writer->writeFromAudioSampleBuffer(audio, 0, 48), "create WAV fixture");
  writer.reset();
  const auto id = juce::SHA256(sample).toHexString();
  require(sample.moveFileTo(directory.getChildFile("blobs/" + id + ".wav")), "move fixture blob");
  directory.getChildFile("asset-metadata/" + id + ".json")
      .replaceWithText("{\"name\":\"original.wav\"}");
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
      builder.addEntry(std::make_unique<juce::MemoryInputStream>(
                           replacement.toRawUTF8(), replacement.getNumBytesAsUTF8(), true),
                       0, name, {});
    else
      builder.addEntry(std::unique_ptr<juce::InputStream>(zip.createStreamForEntry(index)), 0, name,
                       {});
  }
  if (extraName.isNotEmpty())
    builder.addEntry(std::make_unique<juce::MemoryInputStream>("unexpected", 10, true), 0,
                     extraName, {});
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
  auto native = document(id);
  native.getDynamicObject()->setProperty("projectId", "bridge-01234567890123456789012345678901");
  auto edits = object({{"startFrame", 2},
                       {"endFrame", 42},
                       {"gain", 0.75},
                       {"reversed", true},
                       {"pitchSemitones", 7.0},
                       {"timeStretch", 2.0},
                       {"fadeInFrames", 30},
                       {"fadeOutFrames", 40}});
  native["engine"].getDynamicObject()->setProperty("sampleEdits", edits);
  native["engine"]["sequence"]["pads"][0].getDynamicObject()->setProperty("edits", edits);
  native["engine"]["sequence"]["clips"][0].getDynamicObject()->setProperty("edits", edits);
  active.getChildFile("asset-metadata/" + id + ".json")
      .replaceWithText("{\"name\":\"original.wav\",\"sourceBpm\":83,\"rights\":{\"basis\":"
                       "\"licensed\",\"reference\":\"local receipt reference\"}}");
  auto recipe = object({{"recipeVersion", 1},
                        {"seed", 42},
                        {"padIndex", 0},
                        {"startBar", 0},
                        {"barCount", 1},
                        {"projectId", native["projectId"]},
                        {"baselineRevision", 3}});
  juce::Array<juce::var> commands;
  commands.add(
      object({{"body", juce::JSON::toString(object({{"commandId", "candidate-choice"},
                                                    {"operation", object({{"type", "branch.select"},
                                                                          {"candidateId", "b"},
                                                                          {"recipe", recipe}})}}),
                                            true)},
              {"result", object({{"status", "applied"}})}}));
  native.getDynamicObject()->setProperty("commands", commands);
  const auto archive = folder.getChildFile("roundtrip.ayotbi2");
  auto result = ayotbi::ProjectFormatV2::write(archive, active, native, {});
  if (result.failed())
    throw std::runtime_error(result.getErrorMessage().toStdString());
  const auto doc = readEntry(archive, "project.json"), history = readEntry(archive, "history.json");
  const auto evidencePath =
      juce::SystemStats::getEnvironmentVariable("AYOTBI_FORMAT_EVIDENCE_DIR", {});
  if (evidencePath.isNotEmpty()) {
    const juce::File evidence(evidencePath);
    evidence.createDirectory();
    archive.copyFileTo(evidence.getChildFile("project-v2-roundtrip.ayotbi2"));
    evidence.getChildFile("project-v2-roundtrip.json").replaceWithText(juce::JSON::toString(doc));
    evidence.getChildFile("project-v2-history.json").replaceWithText(juce::JSON::toString(history));
  }

  require(static_cast<int>(doc["schemaVersion"]) == 2 &&
              doc["format"].toString() == "ayotbi.project",
          "explicit portable v2");
  require(doc["assets"][0]["content"]["sha256"].toString() == id &&
              static_cast<int>(doc["assets"][0]["channels"]) == 2 &&
              static_cast<int>(doc["assets"][0]["frameCount"]) == 48,
          "actual WAV metadata");
  require(static_cast<int>(doc["assets"][0]["sourceBpm"]) == 83 &&
              doc["assets"][0]["rights"]["basis"].toString() == "licensed",
          "declared metadata preserved");
  require(static_cast<double>(doc["state"]["preview"]["edits"]["timeStretch"]) == 2 &&
              static_cast<int>(doc["state"]["preview"]["edits"]["fadeOutFrames"]) == 40,
          "stretch and output fade preserved");
  require(doc["candidateRecipes"][0]["commandId"].toString() == "candidate-choice",
          "actual recorded candidate recipe preserved");
  require(history["entries"][0]["origin"].toString() == "migration-surrogate",
          "legacy history origin is explicit");
  require(juce::JSON::toString(doc).indexOf("pluginPath") < 0 &&
              juce::JSON::toString(doc).indexOf("commands") < 0,
          "paths and full command ledger excluded");
  ayotbi::PreparedProjectPackage prepared;
  result = ayotbi::ProjectFormatV2::prepare(archive, folder, prepared, {});
  if (result.failed())
    throw std::runtime_error(result.getErrorMessage().toStdString());
  require(prepared.document["engine"]["sampleEdits"] == edits, "preview edits roundtrip");
  require(prepared.document["engine"]["sequence"]["pads"][0]["edits"] == edits,
          "pad edits roundtrip");
  require(prepared.document["history"]["undo"].size() == 1 &&
              prepared.document["history"]["redo"].size() == 0,
          "full undo cursor restored");
  require(prepared.stagingDirectory.getChildFile("blobs/" + id + ".wav").existsAsFile(),
          "native asset layout restored");
  auto restoredMetadata =
      juce::JSON::parse(prepared.stagingDirectory.getChildFile("asset-metadata/" + id + ".json"));
  require(restoredMetadata["rights"]["reference"].toString() == "local receipt reference",
          "metadata installed with project");
  const auto orphan = makeAsset(prepared.stagingDirectory, 0.25f);
  const auto exportedAgain = folder.getChildFile("again.ayotbi2");
  result = ayotbi::ProjectFormatV2::write(exportedAgain, prepared.stagingDirectory,
                                          prepared.document, {});
  if (result.failed())
    throw std::runtime_error(result.getErrorMessage().toStdString());
  const auto againDocument = readEntry(exportedAgain, "project.json");
  bool preservedUnused = false;
  for (const auto &entry : *againDocument["assets"].getArray())
    if (entry["id"].toString() == orphan && entry["rights"]["basis"].toString() == "unknown")
      preservedUnused = true;
  require(preservedUnused && againDocument["assets"].size() == 2,
          "unplaced imported asset and unknown metadata preserved");
  auto again = readEntry(exportedAgain, "history.json");
  require(again["entries"][0]["commandId"] == history["entries"][0]["commandId"] &&
              again["entries"][0]["origin"] == history["entries"][0]["origin"],
          "migration identity preserved on second export");
  prepared.stagingDirectory.deleteRecursively();
  const auto sourceBytes = active.getChildFile("blobs/" + id + ".wav").getSize();
  const auto damaged = folder.getChildFile("damaged.ayotbi2");
  auto invalid = doc.clone();
  invalid.getDynamicObject()->setProperty("schemaVersion", 99);
  rebuild(archive, damaged, "project.json", juce::JSON::toString(invalid));
  require(ayotbi::ProjectFormatV2::prepare(damaged, folder, prepared, {}).failed(),
          "unknown version rejected");
  invalid = doc.clone();
  invalid["assets"][0].getDynamicObject()->setProperty("frameCount", 49);
  rebuild(archive, damaged, "project.json", juce::JSON::toString(invalid));
  require(ayotbi::ProjectFormatV2::prepare(damaged, folder, prepared, {}).failed(),
          "real WAV frame mismatch rejected");
  rebuild(archive, damaged, {}, {}, "../escape");
  require(ayotbi::ProjectFormatV2::prepare(damaged, folder, prepared, {}).failed(),
          "traversal rejected");
  rebuild(archive, damaged, "blobs/" + id, "broken original");
  require(ayotbi::ProjectFormatV2::prepare(damaged, folder, prepared, {}).failed(),
          "changed content rejected");
  auto brokenHistory = history.clone();
  brokenHistory.getDynamicObject()->setProperty("cursor", 2);
  rebuild(archive, damaged, "history.json", juce::JSON::toString(brokenHistory));
  require(ayotbi::ProjectFormatV2::prepare(damaged, folder, prepared, {}).failed(),
          "invalid cursor rejected");
  const auto preserved = juce::SHA256(archive).toHexString();
  std::atomic<bool> cancelled{true};
  require(ayotbi::ProjectFormatV2::write(archive, active, native, {}, &cancelled).failed() &&
              juce::SHA256(archive).toHexString() == preserved,
          "cancelled write preserves existing destination");
  require(active.getChildFile("blobs/" + id + ".wav").getSize() == sourceBytes,
          "failure preserves active original");
  require(folder.findChildFiles(juce::File::findDirectories, false, ".ayotbi-content-*").isEmpty(),
          "failed import staging cleaned");
}
} // namespace
int main() {
  const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory)
                          .getNonexistentChildFile("ayotbi-format-tests", "", false);
  folder.createDirectory();
  int status = 0;
  try {
    tests(folder);
    std::cout << "Portable v2 integrity, metadata, history and failure preservation passed\n";
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    status = 1;
  }
  folder.deleteRecursively();
  return status;
}
