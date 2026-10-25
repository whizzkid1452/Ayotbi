#include "../assets/asset-metadata.h"
#include "../assets/asset-store.h"
#include "../audio-engine/audio-engine.h"
#include "project-format.h"
#include <cmath>
#include <future>
#include <iostream>
#include <stdexcept>
namespace {
void require(bool value, const juce::String &message) {
  if (!value)
    throw std::runtime_error(message.toStdString());
}
juce::var normalized(juce::var state) {
  auto path = state["samplePath"].toString();
  state = state.clone();
  state.getDynamicObject()->removeProperty("samplePath");
  state.getDynamicObject()->setProperty(
      "sampleAssetId",
      path.isEmpty() ? juce::String() : juce::File(path).getFileNameWithoutExtension());
  return state;
}
juce::var stored(juce::var current, const juce::var &previous) {
  auto id = current["sampleAssetId"];
  current = current.clone();
  current.getDynamicObject()->removeProperty("sampleAssetId");
  return ayotbi::object({{"storageVersion", 2},
                         {"projectId", "bridge-12345678901234567890123456789012"},
                         {"revision", 7},
                         {"sampleAssetId", id},
                         {"engine", current},
                         {"history", ayotbi::object({{"version", 1},
                                                     {"undo", juce::Array<juce::var>{previous}},
                                                     {"redo", juce::Array<juce::var>()}})},
                         {"commands", juce::Array<juce::var>()}});
}
ayotbi::OfflineRenderResult render(ayotbi::AudioEngine &engine, const juce::File &file) {
  juce::String error;
  auto job = ayotbi::prepareOfflineRender(engine.captureOfflineRender(), error);
  require(job != nullptr, error);
  return std::async(std::launch::async, [job, file] { return job->render(file); }).get();
}
void tests(const juce::File &folder) {
  auto active = folder.getChildFile("active");
  active.createDirectory();
  auto waveFile = folder.getChildFile("source.wav");
  juce::WavAudioFormat wav;
  std::unique_ptr<juce::OutputStream> output = waveFile.createOutputStream();
  auto writer = wav.createWriterFor(
      output,
      juce::AudioFormatWriterOptions().withSampleRate(48000).withNumChannels(1).withBitsPerSample(
          24));
  juce::AudioBuffer<float> pcm(1, 4800);
  for (int i = 0; i < pcm.getNumSamples(); ++i)
    pcm.setSample(0, i,
                  0.4f * static_cast<float>(
                             std::sin(2 * juce::MathConstants<double>::pi * 440 * i / 48000.0)));
  require(writer && writer->writeFromAudioSampleBuffer(pcm, 0, pcm.getNumSamples()),
          "create real WAV");
  writer.reset();
  ayotbi::AssetStore assets(active);
  ayotbi::StoredAsset asset;
  require(assets.importFile(waveFile, asset).wasOk(), "import immutable WAV");
  auto metadata = ayotbi::emptyAssetMetadata();
  metadata.getDynamicObject()->setProperty("sourceBpm", 91);
  require(assets.setMetadata(asset.id, metadata).wasOk(), "persist unknown-rights metadata");
  ayotbi::AudioEngine engine;
  engine.setAssetResolver([active](const juce::String &id, juce::String &) {
    return active.getChildFile("blobs/" + id + ".wav");
  });
  require(engine.loadSample(asset.file).isEmpty(), "load real preview");
  auto previous = normalized(engine.persistentState());
  auto edits = ayotbi::object({{"startFrame", 100},
                               {"endFrame", 4000},
                               {"gain", 0.7},
                               {"reversed", true},
                               {"pitchSemitones", 5.0},
                               {"timeStretch", 1.5},
                               {"fadeInFrames", 100},
                               {"fadeOutFrames", 200}});
  require(engine.setSampleEdits(edits).isEmpty(), "render actual sample DSP");
  require(engine
              .editSequence(ayotbi::object({{"type", "sequence.assignPad"},
                                            {"padIndex", 0},
                                            {"assetId", asset.id},
                                            {"edits", edits}}))
              .isEmpty(),
          "assign edited pad");
  require(engine
              .editSequence(ayotbi::object(
                  {{"type", "sequence.setStep"}, {"padIndex", 0}, {"step", 0}, {"velocity", 0.8}}))
              .isEmpty(),
          "set actual pattern");
  require(engine
              .editSequence(ayotbi::object({{"type", "sequence.placeClip"},
                                            {"clipId", "engine-clip"},
                                            {"assetId", asset.id},
                                            {"trackIndex", 1},
                                            {"startTick", 240},
                                            {"lengthTicks", 960},
                                            {"edits", edits}}))
              .isEmpty(),
          "place edited clip");
  require(engine.editSequence(ayotbi::object({{"type", "sequence.setTempo"}, {"tempoBpm", 300.0}}))
              .isEmpty(),
          "set tempo");
  require(engine.editSequence(ayotbi::object({{"type", "sequence.setEnabled"}, {"enabled", true}}))
              .isEmpty(),
          "set pattern mode");
  engine.setGain(0.4f);
  require(engine
              .editMixer(ayotbi::object({{"type", "mixer.setTrack"},
                                         {"trackIndex", 1},
                                         {"gain", 0.3},
                                         {"pan", -0.2},
                                         {"muted", false},
                                         {"solo", false}}))
              .isEmpty(),
          "set independent track mix");
  const auto plugin = juce::SystemStats::getEnvironmentVariable("AYOTBI_TEST_PLUGIN", {});
  if (plugin.isNotEmpty()) {
    require(engine.loadPlugin(juce::File(plugin)).isEmpty(), "load real legacy master");
    require(engine.loadTrackPlugin(1, juce::File(plugin)).isEmpty(), "load real track plugin");
  }
  auto before = render(engine, folder.getChildFile("before.wav"));
  require(before.succeeded && before.peak > 0, "render before migration");
  auto current = normalized(engine.persistentState());
  auto document = stored(current, previous);
  const auto archive = folder.getChildFile("project.ayotbi2");
  auto access = ayotbi::nativeProjectPluginAccess();
  auto written = ayotbi::ProjectFormatV2::write(archive, active, document, access);
  require(written.wasOk(), written.getErrorMessage());
  if (plugin.isNotEmpty()) {
    juce::ZipFile zip(archive);
    std::unique_ptr<juce::InputStream> documentStream(
        zip.createStreamForEntry(zip.getIndexOfFileName("project.json")));
    require(documentStream != nullptr, "portable metadata entry exists");
    const auto portable = juce::JSON::parse(documentStream->readEntireStreamAsString());
    require(portable["plugins"].size() == 2 && portable["plugins"][0]["parameters"].size() > 0,
            "real master and track product metadata exported");
    std::cout << "plugin-identity=" << portable["plugins"][0]["name"].toString() << ":"
              << portable["plugins"][0]["version"].toString()
              << " first-parameter-id=" << portable["plugins"][0]["parameters"][0]["id"].toString()
              << "\n";
    auto unavailable = access;
    unavailable.resolve = [](const juce::var &, juce::String &error) {
      error = "Exact plugin unavailable";
      return juce::String();
    };
    ayotbi::PreparedProjectPackage rejected;
    require(ayotbi::ProjectFormatV2::prepare(archive, folder, rejected, unavailable).failed() &&
                rejected.stagingDirectory == juce::File(),
            "missing exact product refuses import before replacement");
    require(juce::SHA256(asset.file).toHexString() == asset.id,
            "missing product preserves active original");
  }
  ayotbi::PreparedProjectPackage prepared;
  auto result = ayotbi::ProjectFormatV2::prepare(archive, folder, prepared,
                                                 ayotbi::nativeProjectPluginAccess());
  require(result.wasOk(), result.getErrorMessage());
  juce::File backup;
  require(ayotbi::ProjectPackage::install(active, prepared, backup).wasOk(), "atomic project swap");
  auto installed = prepared.document;
  auto state = ayotbi::ProjectPackage::resolveEngineState(
      installed["engine"], installed["sampleAssetId"].toString(), active);
  auto sample = ayotbi::AudioEngine::prepareSampleState(state);
  juce::String error;
  auto resolver = [active](const juce::String &id, juce::String &) {
    return active.getChildFile("blobs/" + id + ".wav");
  };
  auto graph = ayotbi::AudioEngine::prepareSequenceState(state, resolver, error);
  require(graph != nullptr, error);
  require(engine.restorePreparedState(state, std::move(sample), std::move(graph)).isEmpty(),
          "apply prepared project to actual engine");
  auto after = render(engine, folder.getChildFile("after.wav"));
  require(after.succeeded && after.frames == before.frames && after.peak > 0,
          "actual eight-bar render length and output preserved");
  require(static_cast<double>(engine.snapshot()["sample"]["edits"]["timeStretch"]) == 1.5 &&
              static_cast<int>(engine.snapshot()["sequence"]["clips"].size()) == 1,
          "engine sample and clip restored");
  require(engine.persistentState()["pluginState"] == state["pluginState"],
          "legacy master opaque state restored");
  auto checkpoint = installed["history"]["undo"][0];
  auto undo = ayotbi::ProjectPackage::resolveEngineState(
      checkpoint, checkpoint["sampleAssetId"].toString(), active);
  require(engine.restore(undo).isEmpty() && !engine.isSequenceEnabled(),
          "actual historical preview mode restores");
  require(engine.restore(state).isEmpty() && engine.isSequenceEnabled(),
          "actual current pattern mode restores again");
  // Reopen from the installed on-disk document in an independent engine.
  auto saved = juce::JSON::parse(active.getChildFile("project.json"));
  ayotbi::AudioEngine reopened;
  reopened.setAssetResolver(resolver);
  require(reopened
              .restore(ayotbi::ProjectPackage::resolveEngineState(
                  saved["engine"], saved["sampleAssetId"].toString(), active))
              .isEmpty(),
          "reopen installed document in independent engine");
  if (plugin.isEmpty()) {
    auto first = folder.getChildFile("before.wav"), second = folder.getChildFile("after.wav");
    require(juce::SHA256(first).toHexString() == juce::SHA256(second).toHexString(),
            "deterministic edited eight-bar PCM preserved exactly");
  }
  require(backup.getChildFile("blobs/" + asset.id + ".wav").existsAsFile(),
          "previous project original preserved");
  std::cout << "engine-roundtrip frames=" << after.frames
            << " plugin=" << (plugin.isEmpty() ? "none" : "actual installed product")
            << " peak-before=" << before.peak << " peak-after=" << after.peak << "\n";
}
} // namespace
int main() {
  juce::ScopedJuceInitialiser_GUI gui;
  auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory)
                    .getNonexistentChildFile("ayotbi-format-engine", "", false);
  folder.createDirectory();
  int status = 0;
  try {
    tests(folder);
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    status = 1;
  }
  folder.deleteRecursively();
  return status;
}
