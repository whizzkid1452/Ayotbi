#include "hosted-plugin.h"
#include <cassert>
#include <chrono>
#include <cmath>
#include <csignal>
#include <iostream>
#include <thread>
#include <unistd.h>

using namespace ayotbi;
int main(int argc, char **argv) {
  juce::ScopedJuceInitialiser_GUI gui;
  juce::String error;
  {
    auto plugin = createTestHostedPlugin("test-audio-gain", true, error); assert(plugin);
    juce::AudioBuffer<float> buffer(2, 256); juce::MidiBuffer midi;
    for (int channel = 0; channel < 2; ++channel) for (int frame = 0; frame < 256; ++frame) buffer.setSample(channel, frame, 1);
    plugin->processBlock(buffer, midi); assert(!plugin->failed()); assert(std::abs(buffer.getSample(0, 100) - 0.5f) < 0.001);
    assert(dynamic_cast<juce::HostedAudioProcessorParameter *>(plugin->getParameters()[0])->getParameterID() == "test-gain");
    plugin->getParameters()[0]->setValueNotifyingHost(0.25); assert(plugin->flush());
    for (int channel = 0; channel < 2; ++channel) for (int frame = 0; frame < 256; ++frame) buffer.setSample(channel, frame, 1);
    plugin->processBlock(buffer, midi); assert(std::abs(buffer.getSample(1, 100) - 0.25f) < 0.001);
  }
  {
    auto plugin = createTestHostedPlugin("test-audio-gain", false, error); assert(plugin); assert(plugin->getLatencySamples() == 512);
    juce::AudioBuffer<float> buffer(2, 256); juce::MidiBuffer midi;
    long maximumMicros = 0;
    for (int block = 0; block < 16; ++block) {
      for (int channel = 0; channel < 2; ++channel) for (int frame = 0; frame < 256; ++frame) buffer.setSample(channel, frame, 1);
      const auto began = std::chrono::steady_clock::now(); plugin->processBlock(buffer, midi);
      maximumMicros = std::max<long>(maximumMicros, std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - began).count());
      assert(!plugin->failed()); assert(std::abs(buffer.getSample(0, 100) - (block < 2 ? 0.0f : 0.5f)) < 0.001f);
      std::this_thread::sleep_for(std::chrono::milliseconds(6));
    }
    plugin->reset();
    assert(!plugin->failed());
    for (int block = 0; block < 4; ++block) {
      for (int channel = 0; channel < 2; ++channel) for (int frame = 0; frame < 256; ++frame) buffer.setSample(channel, frame, 0.2f);
      plugin->processBlock(buffer, midi); assert(!plugin->failed());
      assert(std::abs(buffer.getSample(0, 100) - (block < 2 ? 0.0f : 0.1f)) < 0.001f);
      std::this_thread::sleep_for(std::chrono::milliseconds(6));
    }
    assert(maximumMicros < 3000); std::cout << "realtime IPC delay=512 frames, maximum callback=" << maximumMicros << "us\n";
  }
  for (const auto &mode : {"test-audio-crash", "test-audio-hang", "test-audio-malformed"}) {
    auto plugin = createTestHostedPlugin(mode, false, error); assert(plugin);
    juce::MemoryBlock before; plugin->getStateInformation(before);
    juce::AudioBuffer<float> buffer(2, 256); juce::MidiBuffer midi;
    for (int block = 0; block < 5 && !plugin->failed(); ++block) {
      buffer.clear();
      const auto begin = std::chrono::steady_clock::now(); plugin->processBlock(buffer, midi);
      assert(std::chrono::steady_clock::now() - begin < std::chrono::milliseconds(3));
      std::this_thread::sleep_for(std::chrono::milliseconds(6));
    }
    assert(plugin->failed()); juce::MemoryBlock after; plugin->getStateInformation(after); assert(before == after);
  }
  if (argc > 1) {
    auto plugin = createHostedPlugin(juce::File(argv[1]), 48000, 256, true, error);
    if (!plugin) { std::cerr << error << "\n"; return 1; }
    auto *hosted = dynamic_cast<HostedPlugin *>(plugin.get()); assert(hosted && hosted->workerPid() != ::getpid());
    if (!plugin->getParameters().isEmpty()) {
      const auto *parameter = dynamic_cast<const juce::HostedAudioProcessorParameter *>(plugin->getParameters()[0]);
      assert(parameter && parameter->getParameterID().isNotEmpty());
      std::cout << "actual exposed parameter ID=" << parameter->getParameterID() << "\n";
    }
    if (juce::SystemStats::getEnvironmentVariable("AYOTBI_HOST_COMPARE_DIRECT", "") == "1") {
    juce::AudioPluginFormatManager comparisonFormats; juce::addDefaultFormatsToManager(comparisonFormats);
    juce::PluginDescription comparisonDescription; plugin->fillInPluginDescription(comparisonDescription);
    auto comparison = comparisonFormats.createPluginInstance(comparisonDescription, 48000, 256, error);
    if (comparison) {
      assert(comparison->getParameters().size() == plugin->getParameters().size());
      for (int index = 0; index < comparison->getParameters().size(); ++index) {
        const auto *reference = dynamic_cast<const juce::HostedAudioProcessorParameter *>(comparison->getParameters()[index]);
        const auto *remote = dynamic_cast<const juce::HostedAudioProcessorParameter *>(plugin->getParameters()[index]);
        assert(remote && reference && remote->getParameterID() == reference->getParameterID());
      }
      std::cout << "test-only direct reference: all actual parameter IDs match remote proxy\n";
      auto layout = comparison->getBusesLayout(); layout.inputBuses.set(0, juce::AudioChannelSet::stereo()); layout.outputBuses.set(0, juce::AudioChannelSet::stereo()); comparison->setBusesLayout(layout);
      comparison->setRateAndBufferSizeDetails(48000, 256); comparison->prepareToPlay(48000, 256);
      if (!comparison->getParameters().isEmpty()) comparison->getParameters()[0]->setValueNotifyingHost(0.85f);
      juce::AudioBuffer<float> direct(2, 256); juce::MidiBuffer events; double delta = 0;
      for (int block = 0; block < 100; ++block) {
        for (int channel = 0; channel < 2; ++channel) for (int frame = 0; frame < 256; ++frame) direct.setSample(channel, frame, 0.1f * std::sin(static_cast<float>(block * 256 + frame) * 0.0576f));
        juce::AudioBuffer<float> original(direct); comparison->processBlock(direct, events);
        for (int frame = 0; frame < 256; ++frame) delta += std::abs(direct.getSample(0, frame) - original.getSample(0, frame));
      }
      std::cout << "test-only direct reference difference=" << delta << "\n"; comparison->releaseResources(); comparison.reset();
    }
    }
    const bool testEditor = juce::SystemStats::getEnvironmentVariable("AYOTBI_HOST_TEST_EDITOR", "") == "1";
    if (testEditor) { hosted->openRemoteEditor(); std::this_thread::sleep_for(std::chrono::milliseconds(1000)); hosted->closeRemoteEditor(); }
    juce::AudioBuffer<float> buffer(2, 256); juce::MidiBuffer midi; double difference = 0;
    for (int block = 0; block < 100; ++block) {
      for (int channel = 0; channel < 2; ++channel) for (int frame = 0; frame < 256; ++frame)
        buffer.setSample(channel, frame, 0.1f * std::sin(static_cast<float>(block * 256 + frame) * 0.0576f));
      juce::AudioBuffer<float> original(buffer); plugin->processBlock(buffer, midi); assert(!hosted->failed());
      for (int frame = 0; frame < 256; ++frame) difference += std::abs(buffer.getSample(0, frame) - original.getSample(0, frame));
    }
    if (!plugin->getParameters().isEmpty()) {
      plugin->getParameters()[0]->setValueNotifyingHost(0.85); assert(hosted->flush());
      for (int block = 0; block < 100; ++block) {
        for (int channel = 0; channel < 2; ++channel) for (int frame = 0; frame < 256; ++frame) buffer.setSample(channel, frame, 0.1f * std::sin(static_cast<float>(block * 256 + frame) * 0.0576f));
        juce::AudioBuffer<float> original(buffer); plugin->processBlock(buffer, midi); assert(!hosted->failed());
        for (int frame = 0; frame < 256; ++frame) difference += std::abs(buffer.getSample(0, frame) - original.getSample(0, frame));
      }
    }
    std::cout << "actual plugin " << plugin->getName() << " difference=" << difference << " processed=" << hosted->processedBlocks() << " changed=" << hosted->changedBlocks() << " pid=" << hosted->workerPid() << "\n";
    assert(difference > 0.001);
    if (testEditor) { hosted->openRemoteEditor(); assert(!hosted->failed()); hosted->closeRemoteEditor(); }
    {
      auto realtime = createHostedPlugin(juce::File(argv[1]), 48000, 256, false, error);
      assert(realtime);
      auto *remote = dynamic_cast<HostedPlugin *>(realtime.get()); assert(remote);
      long maximumMicros = 0; double energy = 0;
      for (int block = 0; block < 100; ++block) {
        for (int channel = 0; channel < 2; ++channel) for (int frame = 0; frame < 256; ++frame)
          buffer.setSample(channel, frame, 0.1f * std::sin(static_cast<float>(block * 256 + frame) * 0.0576f));
        const auto began = std::chrono::steady_clock::now(); realtime->processBlock(buffer, midi);
        maximumMicros = std::max<long>(maximumMicros, std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - began).count());
        assert(!remote->failed());
        for (int frame = 0; frame < 256; ++frame) energy += std::abs(buffer.getSample(0, frame));
        std::this_thread::sleep_for(std::chrono::milliseconds(6));
      }
      assert(maximumMicros < 3000 && energy > 1 && remote->changedBlocks() > 0);
      std::cout << "actual realtime energy=" << energy << " changed=" << remote->changedBlocks() << " maximum callback=" << maximumMicros << "us\n";
    }
    ::kill(hosted->workerPid(), SIGSTOP);
    buffer.clear(); const auto begin = std::chrono::steady_clock::now(); plugin->processBlock(buffer, midi);
    assert(hosted->failed()); assert(std::chrono::steady_clock::now() - begin < std::chrono::milliseconds(2500));
  }
  std::cout << "offline gain, callback deadline, crash/hang/malformed audio, opaque preservation: ok\n";
}
