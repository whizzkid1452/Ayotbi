#include "offline-render.h"
#include "track-render-source.h"
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>

void branchComparisonTests();

namespace {
void require(bool value, const char *message) {
  if (!value)
    throw std::runtime_error(message);
}

ayotbi::OfflineRenderInput signal(int frames = 4800, float amplitude = 0.5f) {
  ayotbi::OfflineRenderInput input;
  input.samples.setSize(2, frames);
  for (int channel = 0; channel < 2; ++channel)
    for (int frame = 0; frame < frames; ++frame)
      input.samples.setSample(channel, frame, amplitude * (channel == 0 ? 1 : -1));
  return input;
}

class TestProcessor final : public juce::AudioProcessor {
public:
  TestProcessor(float factor, double tailSeconds = 0, int delayFrames = 0, bool nonFinite = false, int unreportedTailFrames = 0)
      : AudioProcessor(BusesProperties().withInput("Input", juce::AudioChannelSet::stereo(), true)
                           .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
        factor(factor), tail(tailSeconds), delayFrames(delayFrames), nonFinite(nonFinite), unreportedTailFrames(unreportedTailFrames) {
    setLatencySamples(delayFrames);
  }
  const juce::String getName() const override { return "Isolated test effect"; }
  void prepareToPlay(double, int) override {
    delay.setSize(2, std::max(1, delayFrames));
    delay.clear();
    cursor = 0;
  }
  void releaseResources() override {}
  void processBlock(juce::AudioBuffer<float> &buffer, juce::MidiBuffer &) override {
    ++calls;
    for (int frame = 0; frame < buffer.getNumSamples(); ++frame) {
      for (int channel = 0; channel < 2; ++channel) {
        const auto value = buffer.getSample(channel, frame) * factor;
        auto output = delayFrames > 0 ? delay.getSample(channel, cursor) : value;
        if (value != 0)
          remainingTail[channel] = unreportedTailFrames;
        else if (remainingTail[channel] > 0) {
          output += 0.01f;
          --remainingTail[channel];
        }
        if (delayFrames > 0)
          delay.setSample(channel, cursor, value);
        buffer.setSample(channel, frame, nonFinite ? std::numeric_limits<float>::quiet_NaN() : output);
      }
      cursor = (cursor + 1) % std::max(1, delayFrames);
    }
  }
  double getTailLengthSeconds() const override { return tail; }
  bool acceptsMidi() const override { return false; }
  bool producesMidi() const override { return false; }
  bool hasEditor() const override { return false; }
  juce::AudioProcessorEditor *createEditor() override { return nullptr; }
  int getNumPrograms() override { return 1; }
  int getCurrentProgram() override { return 0; }
  void setCurrentProgram(int) override {}
  const juce::String getProgramName(int) override { return {}; }
  void changeProgramName(int, const juce::String &) override {}
  void getStateInformation(juce::MemoryBlock &) override {}
  void setStateInformation(const void *bytes, int size) override {
    if (size == static_cast<int>(sizeof(float)))
      std::memcpy(&factor, bytes, sizeof(float));
  }
  int calls = 0;

private:
  float factor;
  double tail;
  int delayFrames;
  bool nonFinite;
  int unreportedTailFrames, remainingTail[2]{0, 0};
  juce::AudioBuffer<float> delay;
  int cursor = 0;
};

std::unique_ptr<juce::AudioFormatReader> read(const juce::File &file) {
  juce::WavAudioFormat wav;
  auto stream = file.createInputStream();
  require(stream != nullptr, "export file exists");
  return std::unique_ptr<juce::AudioFormatReader>(wav.createReaderFor(stream.release(), true));
}

class AlignedTwoTrackSource final : public ayotbi::OfflineSource {
public:
  explicit AlignedTwoTrackSource(bool muteSecond) : muteSecond(muteSecond) {
    std::array<int, ayotbi::mixerTrackCount> latencies{};
    latencies[0] = 3;
    mixer.setLatencies(latencies);
    settings[0].gain = 0.25f;
    settings[1].gain = 0.5f;
    settings[1].muted = muteSecond;
  }
  juce::int64 lengthFrames() const override { return 4800; }
  int latencyFrames() const override { return mixer.latencyFrames(); }
  juce::String renderNext(juce::AudioBuffer<float> &output, int frames) override {
    for (int frame = 0; frame < frames; ++frame, ++cursor) {
      ayotbi::StereoMixer::TrackFrame tracks{};
      if (cursor == 0) tracks[1] = {0.4f, 0.4f};
      if (cursor == 3) tracks[0] = {0.4f, 0.4f};
      const auto mixed = mixer.processFrame(tracks, settings);
      output.setSample(0, frame, mixed[0]);
      output.setSample(1, frame, mixed[1]);
    }
    return {};
  }
private:
  bool muteSecond;
  int cursor = 0;
  ayotbi::StereoMixer mixer;
  ayotbi::StereoMixer::Settings settings;
};

void multiTrackTests(const juce::File &folder) {
  for (bool muted : {false, true}) {
    ayotbi::OfflineRenderInput input;
    input.source = std::make_shared<AlignedTwoTrackSource>(muted);
    auto master = std::make_unique<TestProcessor>(1, 0, 7);
    ayotbi::OfflineRenderJob job(std::move(input), std::move(master));
    require(job.prepare().isEmpty(), "prepare parallel tracks plus legacy master");
    const auto file = folder.getChildFile(muted ? "tracks-muted.wav" : "tracks-pdc.wav");
    const auto result = job.render(file);
    require(result.succeeded && result.frames == 4800, "combined track/master latency does not extend musical length");
    require(std::abs(result.peak - (muted ? 0.1 : 0.3)) < 1e-6, "two independent gains and mute reach WAV");
    auto reader = read(file);
    juce::AudioBuffer<float> first(2, 16);
    reader->read(&first, 0, 16, 0, true, true);
    require(std::abs(first.getSample(0, 0) - (muted ? 0.1 : 0.3)) < 1e-6, "parallel impulses align at WAV frame zero after aggregate compensation");
    for (int frame = 1; frame < 16; ++frame)
      require(std::abs(first.getSample(0, frame)) < 1e-7, "no misaligned second impulse");
  }
  for (bool muted : {false, true}) {
    auto graph = std::make_unique<ayotbi::PreparedSequence>();
    graph->document.enabled = true;
    graph->document.tempoBpm = 120;
    graph->document.clips = {{"one", "asset-one", 1, 0, 240}, {"two", "asset-two", 2, 960, 240}};
    auto sample = std::make_shared<ayotbi::SequenceSample>();
    sample->left = {0.4f}; sample->right = {0.2f};
    graph->clips[0] = graph->clips[1] = sample;
    require(ayotbi::prepareSequenceEvents(*graph), "prepare actual eight-bar graph");
    auto rack = std::make_unique<ayotbi::TrackPluginRack>();
    rack->prepare(48000, 256);
    auto mix = [](int track, float gain, bool mute) {
      auto *value = new juce::DynamicObject();
      value->setProperty("type", "mixer.setTrack"); value->setProperty("trackIndex", track);
      value->setProperty("gain", gain); value->setProperty("pan", 0);
      value->setProperty("muted", mute); value->setProperty("solo", false);
      return juce::var(value);
    };
    require(rack->edit(mix(1, 0.25f, false)).isEmpty(), "track one gain");
    require(rack->edit(mix(2, 0.5f, muted)).isEmpty(), "track two independent gain/mute");
    ayotbi::OfflineRenderInput input;
    input.source = std::make_shared<ayotbi::TrackRenderSource>(std::move(graph), juce::AudioBuffer<float>(), std::move(rack));
    ayotbi::OfflineRenderJob job(std::move(input), nullptr);
    require(job.prepare().isEmpty(), "prepare actual graph/rack offline consumer");
    const auto file = folder.getChildFile(muted ? "eight-bars-muted.wav" : "eight-bars.wav");
    const auto result = job.render(file);
    require(result.succeeded && result.frames == 768000, "120BPM eight bars are exactly sixteen seconds");
    require(std::abs(result.peak - (muted ? 0.1 : 0.2)) < 1e-6, "actual graph/rack gain and mute reach WAV peak");
    auto reader = read(file);
    require(reader->lengthInSamples == 768000 && reader->bitsPerSample == 24, "eight-bar WAV length and precision");
    juce::AudioBuffer<float> first(2, 1), second(2, 1);
    reader->read(&first, 0, 1, 0, true, true);
    reader->read(&second, 0, 1, 24000, true, true);
    require(std::abs(first.getSample(0, 0) - 0.1) < 1e-6, "first track timeline placement");
    require(std::abs(second.getSample(0, 0) - (muted ? 0 : 0.2)) < 1e-6, "second track independent placement and mute");
  }
}

void tests(const juce::File &folder) {
  branchComparisonTests();
  multiTrackTests(folder);
  {
    auto input = signal();
    input.outputGain = 0.25f;
    ayotbi::OfflineRenderJob job(std::move(input), nullptr);
    require(job.prepare().isEmpty(), "dry prepare");
    const auto file = folder.getChildFile("dry.wav");
    const auto result = job.render(file);
    require(result.succeeded && result.frames == 4800 && result.clippedSamples == 0, "dry render");
    require(std::abs(result.peak - 0.125) < 1e-7, "output gain reflected in peak");
    auto reader = read(file);
    require(reader && reader->sampleRate == 48000 && reader->numChannels == 2 &&
            reader->bitsPerSample == 24 && reader->lengthInSamples == 4800, "48k 24-bit stereo WAV");
    juce::AudioBuffer<float> values(2, 4800);
    require(reader->read(&values, 0, 4800, 0, true, true), "read exported PCM");
    require(std::abs(values.getSample(0, 4799) - 0.125f) < 1e-6 &&
            std::abs(values.getSample(1, 0) + 0.125f) < 1e-6, "stereo PCM and final frame preserved");
  }
  {
    auto input = signal();
    const float checkpointGain = 2.0f;
    input.pluginState.append(&checkpointGain, sizeof(checkpointGain));
    auto effect = std::make_unique<TestProcessor>(1, 0, 32);
    auto *isolated = effect.get();
    ayotbi::OfflineRenderJob job(std::move(input), std::move(effect));
    require(job.prepare().isEmpty(), "effect prepare");
    const auto file = folder.getChildFile("effect.wav");
    const auto result = job.render(file);
    require(result.succeeded && result.frames == 4800 && result.peak == 1 && isolated->calls > 0,
            "isolated effect processes source");
    auto reader = read(file);
    juce::AudioBuffer<float> values(2, 4800);
    reader->read(&values, 0, 4800, 0, true, true);
    require(values.getSample(0, 0) > 0.999f && values.getSample(0, 4799) > 0.999f,
            "plugin latency removed without truncating final source samples");
  }
  {
    auto input = signal();
    input.bypassed = true;
    auto effect = std::make_unique<TestProcessor>(4);
    auto *isolated = effect.get();
    ayotbi::OfflineRenderJob job(std::move(input), std::move(effect));
    require(job.prepare().isEmpty(), "bypass prepare");
    const auto result = job.render(folder.getChildFile("bypass.wav"));
    require(result.succeeded && result.peak == 0.5 && isolated->calls == 0, "bypass skips processing");
  }
  {
    ayotbi::OfflineRenderJob job(signal(), std::make_unique<TestProcessor>(4, 0.01));
    require(job.prepare().isEmpty(), "tail prepare");
    const auto result = job.render(folder.getChildFile("clipped.wav"));
    require(result.succeeded && result.frames == 5280 && result.peak == 2 &&
            result.clippedSamples == 9600 && !result.tailTruncated, "reported tail and clipping counts");
  }
  {
    ayotbi::OfflineRenderJob job(signal(1), std::make_unique<TestProcessor>(1, 20));
    require(job.prepare().isEmpty(), "long tail prepare");
    const auto result = job.render(folder.getChildFile("long-tail.wav"));
    require(result.succeeded && result.frames == 480001 && result.tailTruncated, "tail bounded to 10 seconds");
  }
  {
    ayotbi::OfflineRenderJob job(signal(128), std::make_unique<TestProcessor>(1, 0, 0, false, 960));
    require(job.prepare().isEmpty(), "unreported tail prepare");
    const auto result = job.render(folder.getChildFile("unreported-tail.wav"));
    require(result.succeeded && result.frames == 128 + 960 + 480 && !result.tailTruncated,
            "actual signal tail retained despite zero reported tail");
  }
  {
    const auto file = folder.getChildFile("preserved.wav");
    require(file.replaceWithText("keep original"), "write existing destination");
    ayotbi::OfflineRenderJob job(signal(), std::make_unique<TestProcessor>(1, 0, 0, true));
    require(job.prepare().isEmpty(), "invalid output prepare");
    const auto result = job.render(file);
    require(!result.succeeded && file.loadFileAsString() == "keep original", "invalid audio preserves destination");
    require(folder.findChildFiles(juce::File::findFiles, false, ".*temp*").isEmpty(), "temporary WAV cleaned");
  }
  {
    ayotbi::OfflineRenderJob job(signal(), nullptr);
    require(job.prepare().isEmpty(), "cancel prepare");
    job.cancel();
    const auto destination = folder.getChildFile("cancelled.wav");
    require(!job.render(destination).succeeded && !destination.exists(), "cancel leaves no output");
    require(!job.render(folder.getChildFile("missing/export.wav")).succeeded, "missing folder rejected");
  }
  {
    ayotbi::OfflineRenderInput empty;
    ayotbi::OfflineRenderJob job(std::move(empty), nullptr);
    require(job.prepare().isNotEmpty(), "empty source rejected");
  }
}
} // namespace

void verifyInstalledPlugin(const juce::File &file, const juce::File &folder) {
  juce::AudioPluginFormatManager formats;
  juce::addDefaultFormatsToManager(formats);
  juce::OwnedArray<juce::PluginDescription> descriptions;
  for (auto *format : formats.getFormats())
    if (format->getName() == "VST3")
      format->findAllTypesForFile(descriptions, file.getFullPathName());
  require(!descriptions.isEmpty(), "installed plugin discovered");
  juce::String error;
  auto original = formats.createPluginInstance(*descriptions[0], 48000, 512, error);
  require(original != nullptr, "installed plugin creates checkpoint instance");
  original->setRateAndBufferSizeDetails(48000, 512);
  original->prepareToPlay(48000, 512);
  const auto parameterValue = original->getParameters().isEmpty() ? 0.0f : 0.75f;
  if (!original->getParameters().isEmpty())
    original->getParameters()[0]->setValueNotifyingHost(parameterValue);
  auto input = signal(48000);
  for (int channel = 0; channel < 2; ++channel)
    for (int frame = 0; frame < 48000; ++frame)
      input.samples.setSample(channel, frame, 0.25f * std::sin(frame * 0.0576f));
  input.pluginDescription = *descriptions[0];
  original->getStateInformation(input.pluginState);
  auto job = ayotbi::prepareOfflineRender(std::move(input), error);
  require(job != nullptr, "installed plugin prepares isolated render instance");
  const auto result = job->render(folder.getChildFile("installed-plugin.wav"));
  require(result.succeeded && std::isfinite(result.peak), "installed plugin renders valid WAV");
  auto reader = read(folder.getChildFile("installed-plugin.wav"));
  require(reader->sampleRate == 48000 && reader->bitsPerSample == 24 && reader->numChannels == 2,
          "installed plugin output format");
  juce::AudioBuffer<float> rendered(2, 48000);
  reader->read(&rendered, 0, 48000, 0, true, true);
  double difference = 0;
  for (int frame = 0; frame < 48000; ++frame)
    difference += std::abs(rendered.getSample(0, frame) - 0.25f * std::sin(frame * 0.0576f));
  require(difference > 0.001, "installed plugin changes audio");
  if (!original->getParameters().isEmpty())
    require(std::abs(original->getParameters()[0]->getValue() - parameterValue) < 0.001,
            "original instance parameters preserved");
  original->releaseResources();
  std::cout << "Installed plugin render passed: " << descriptions[0]->name << ", frames="
            << result.frames << ", peak=" << result.peak << ", difference=" << difference << '\n';
}

int main(int argc, char **argv) {
  juce::ScopedJuceInitialiser_GUI initialise;
  const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory)
                          .getNonexistentChildFile("ayotbi-offline-render-tests", "", false);
  folder.createDirectory();
  int status = 0;
  try {
    tests(folder);
    if (argc == 2)
      verifyInstalledPlugin(juce::File(juce::String::fromUTF8(argv[1])), folder);
    std::cout << "9 offline render scenarios passed\n";
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    status = 1;
  }
  folder.deleteRecursively();
  return status;
}
