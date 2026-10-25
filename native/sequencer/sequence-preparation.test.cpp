#include "sequence-preparation.h"
#include "sequence-document.h"
#include "../sample-dsp/sample-edit-state.h"
#include <cassert>
#include <cmath>
#include <iostream>
#include <juce_cryptography/juce_cryptography.h>

using namespace ayotbi;

struct Fixture {
  juce::File folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile("ayotbi-sequence-region", "", false);
  juce::File file;
  std::string id;
  SampleChannels originals;
  Fixture(int frames = 48000) {
    folder.createDirectory();
    file = folder.getChildFile("source.wav");
    std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
    juce::WavAudioFormat format;
    auto writer = format.createWriterFor(stream, juce::AudioFormatWriterOptions().withSampleRate(48000).withNumChannels(2).withBitsPerSample(24));
    assert(writer);
    juce::AudioBuffer<float> buffer(2, frames);
    for (int frame = 0; frame < frames; ++frame) {
      buffer.setSample(0, frame, 0.4f * std::sin(frame * 440.0 * 2 * 3.141592653589793 / 48000));
      buffer.setSample(1, frame, 0.3f * std::cos(frame * 220.0 * 2 * 3.141592653589793 / 48000));
    }
    assert(writer->writeFromAudioSampleBuffer(buffer, 0, frames));
    writer.reset();
    id = juce::SHA256(file).toHexString().toStdString();
    std::unique_ptr<juce::AudioFormatReader> reader(format.createReaderFor(file.createInputStream().release(), true));
    assert(reader && reader->read(&buffer, 0, frames, 0, true, true));
    originals.resize(2);
    for (int channel = 0; channel < 2; ++channel)
      originals[channel].assign(buffer.getReadPointer(channel), buffer.getReadPointer(channel) + frames);
  }
  ~Fixture() { folder.deleteRecursively(); }
  SequenceAssetResolver resolver() const {
    return [expected = id, source = file](const juce::String &requested, juce::String &error) {
      if (requested != juce::String(expected)) error = "missing asset";
      return source;
    };
  }
};

void editedRegionsHaveIndependentSharedCacheAndRoundTrip() {
  Fixture fixture;
  const SampleEdits edits{2400, 12000, 0.5, true, 12, 1.5, 240, 480};
  SequenceDocument document;
  document.enabled = true;
  document.pads[0].assetId = fixture.id;
  document.pads[0].steps[0] = 1;
  document.pads[0].edits = edits;
  document.pads[1].assetId = fixture.id;
  document.clips.push_back({"clip", fixture.id, 2, 0, 3840, edits});
  juce::String error;
  auto graph = buildSequenceGraph(document, fixture.resolver(), error);
  assert(graph && error.isEmpty());
  assert(graph->pads[0]->left.size() == 14400);
  assert(graph->pads[1]->left.size() == 48000);
  assert(graph->pads[0].get() == graph->clips[0].get());
  assert(graph->pads[0].get() != graph->pads[1].get());
  const auto preview = renderSample(fixture.originals, edits);
  assert(preview.error.empty());
  for (size_t frame = 0; frame < preview.channels[0].size(); ++frame) {
    assert(std::abs(graph->pads[0]->left[frame] - preview.channels[0][frame]) < 1e-7f);
    assert(std::abs(graph->pads[0]->right[frame] - preview.channels[1][frame]) < 1e-7f);
  }
  SequenceDocument reopened;
  assert(parseSequence(juce::JSON::parse(juce::JSON::toString(serializeSequence(document))), reopened));
  assert(reopened.pads[0].edits == document.pads[0].edits);
  assert(reopened.clips[0].edits == document.clips[0].edits);
  SequenceSampleCache cache{{sequenceSampleCacheKey(fixture.id, edits), graph->pads[0]},
                            {sequenceSampleCacheKey(fixture.id, {}), graph->pads[1]}};
  int reads = 0;
  auto cached = buildSequenceGraph(reopened, [&](const juce::String &, juce::String &) { ++reads; return juce::File(); }, error, cache);
  assert(cached && reads == 0 && cached->pads[0].get() == graph->pads[0].get());
  auto closeEdits = edits;
  closeEdits.gain = std::nextafter(edits.gain, 1.0);
  assert(sequenceSampleCacheKey(fixture.id, edits) != sequenceSampleCacheKey(fixture.id, closeEdits));
  assert(juce::SHA256(fixture.file).toHexString() == juce::String(fixture.id));
}

void sequenceAndWavContainEditedPcm() {
  Fixture fixture;
  const SampleEdits edits{2400, 4800, 0.5, true, 0, 1, 48, 48};
  SequenceDocument document;
  document.enabled = true;
  document.pads[0].assetId = fixture.id;
  document.pads[0].edits = edits;
  document.pads[0].steps[0] = 1;
  document.clips.push_back({"clip", fixture.id, 3, 0, 3840, edits});
  juce::String error;
  auto graph = buildSequenceGraph(document, fixture.resolver(), error);
  assert(graph);
  const auto frames = static_cast<int>(graph->loopFrames);
  const auto pcm = graph->pads[0];
  SequenceRenderer live, offline;
  live.setGraph(std::move(graph));
  auto frozen = live.copyGraph();
  assert(frozen && frozen->pads[0].get() == pcm.get());
  offline.setGraph(std::move(frozen));
  juce::AudioBuffer<float> output(2, frames);
  SequenceRenderer::TrackFrame tracks;
  for (int frame = 0; frame < frames; ++frame) {
    offline.renderNextFrame(tracks);
    output.setSample(0, frame, tracks[0][0] + tracks[3][0]);
    output.setSample(1, frame, tracks[0][1] + tracks[3][1]);
  }
  assert(live.framePosition() == 0 && offline.framePosition() == 0);
  assert(output.getMagnitude(0, 2400, frames - 2400) == 0);
  const auto wav = fixture.folder.getChildFile("edited-sequence.wav");
  std::unique_ptr<juce::OutputStream> stream = wav.createOutputStream();
  juce::WavAudioFormat format;
  auto writer = format.createWriterFor(stream, juce::AudioFormatWriterOptions().withSampleRate(48000).withNumChannels(2).withBitsPerSample(24));
  assert(writer && writer->writeFromAudioSampleBuffer(output, 0, frames));
  writer.reset();
  std::unique_ptr<juce::AudioFormatReader> reader(format.createReaderFor(wav.createInputStream().release(), true));
  assert(reader && reader->sampleRate == 48000 && reader->bitsPerSample == 24 && reader->lengthInSamples == frames);
  juce::AudioBuffer<float> restored(2, 2401);
  assert(reader->read(&restored, 0, 2401, 0, true, true));
  for (int frame = 0; frame < 2400; ++frame) {
    assert(std::abs(restored.getSample(0, frame) - pcm->left[frame] * 2) < 3e-7f);
    assert(std::abs(restored.getSample(1, frame) - pcm->right[frame] * 2) < 3e-7f);
  }
  assert(restored.getSample(0, 2400) == 0);
}

void invalidRegionsDoNotProducePartialGraphs() {
  Fixture fixture(480);
  SequenceDocument document;
  document.pads[0].assetId = fixture.id;
  document.pads[0].edits = SampleEdits{0, 481, 1, false, 0, 1, 0, 0};
  juce::String error;
  assert(!buildSequenceGraph(document, fixture.resolver(), error) && error.isNotEmpty());
  document.pads[0].edits.reset();
  document.pads[0].assetId = std::string(64, '0');
  assert(!buildSequenceGraph(document, [file = fixture.file](const juce::String &, juce::String &) { return file; }, error));
  assert(juce::SHA256(fixture.file).toHexString() == juce::String(fixture.id));
}

void memoryLimitRejectsBeforeRenderingLongRegions() {
  Fixture fixture(48000 * 120);
  SequenceDocument document;
  for (int pad = 0; pad < sequencePadCount; ++pad) {
    document.pads[pad].assetId = fixture.id;
    document.pads[pad].edits = SampleEdits{0, 48000 * 120, (pad + 1) / 16.0, false, 12, 2, 0, 0};
  }
  juce::String error;
  assert(!buildSequenceGraph(document, fixture.resolver(), error));
  assert(error.contains("512MB"));
  assert(juce::SHA256(fixture.file).toHexString() == juce::String(fixture.id));
}

void strictRegionMetadataAndLegacyDocuments() {
  SequenceDocument document, decoded;
  auto state = serializeSequence(document);
  for (auto &pad : *state["pads"].getArray()) pad.getDynamicObject()->removeProperty("edits");
  assert(parseSequence(state, decoded));
  auto operation = juce::JSON::parse("{\"type\":\"sequence.assignPad\",\"padIndex\":0,\"assetId\":\"" + juce::String::repeatedString("a", 64) + "\"}");
  assert(validSequenceOperation(operation));
  operation.getDynamicObject()->setProperty("edits", sampleEditsState({0, 48000, 1, false, 0, 1, 0, 0}));
  assert(validSequenceOperation(operation));
  operation["edits"].getDynamicObject()->setProperty("sourcePath", "/private/source.wav");
  assert(!validSequenceOperation(operation));
  operation["edits"].getDynamicObject()->removeProperty("sourcePath");
  operation["edits"].getDynamicObject()->setProperty("fadeInFrames", 48001);
  assert(!validSequenceOperation(operation));
  state["pads"][0].getDynamicObject()->setProperty("edits", sampleEditsState({0, 48000, 1, false, 0, 1, 0, 0}));
  assert(!parseSequence(state, decoded)); // 미할당 패드는 편집 원본을 가질 수 없다.
}

int main() {
  editedRegionsHaveIndependentSharedCacheAndRoundTrip();
  sequenceAndWavContainEditedPcm();
  invalidRegionsDoNotProducePartialGraphs();
  memoryLimitRejectsBeforeRenderingLongRegions();
  strictRegionMetadataAndLegacyDocuments();
  std::cout << "sequence-preparation: region DSP, preview equivalence, cache identity/dedup, reopen, stereo 48k/24bit WAV, invalid bounds and immutable source passed\n";
}
