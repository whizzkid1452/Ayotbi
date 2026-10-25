#include "branch-comparison.h"
#include <chrono>
#include <cmath>
#include <iostream>
#include <sys/stat.h>

namespace {
void require(bool value, const char *message) { if (!value) { std::cerr << message << '\n'; std::exit(1); } }
void finish(ayotbi::BranchComparison &comparison) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (comparison.running() && std::chrono::steady_clock::now() < end)
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  require(!comparison.running(), "comparison worker must finish");
  comparison.poll();
}
std::array<ayotbi::OfflineRenderInput, 4> inputs() {
  std::array<ayotbi::OfflineRenderInput, 4> result;
  for (int index = 0; index < 4; ++index) {
    result[index].samples.setSize(2, 768000);
    for (int frame = 0; frame < 768000; ++frame) {
      const auto value = static_cast<float>((index + 1) * 0.1 * std::sin(2 * 3.141592653589793 * (220 + index * 110) * frame / 48000.0));
      result[index].samples.setSample(0, frame, value);
      result[index].samples.setSample(1, frame, value);
    }
  }
  return result;
}
}
void branchComparisonTests() {
  std::array<ayotbi::CandidatePlan, 3> plans{{{"a", "one", {{96, 0}}}, {"b", "two", {{97, 0.5f}}}, {"c", "three", {{98, 0.8f}}}}};
  ayotbi::BranchComparison comparison({3, 6, 2, 42}, plans, "project-fixture", 7);
  const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("ayotbi-branch-" + comparison.id);
  require(comparison.start(inputs()).isEmpty(), "start actual offline comparison");
  finish(comparison);
  require(comparison.ready(), "four real renders are ready");
  struct stat info{};
  require(::stat(folder.getFullPathName().toRawUTF8(), &info) == 0 && (info.st_mode & 0777) == 0700, "private comparison directory");
  require(::stat(folder.getChildFile("0.wav").getFullPathName().toRawUTF8(), &info) == 0 && (info.st_mode & 0777) == 0600, "private WAV permissions");
  const auto snapshot = comparison.snapshot("");
  require(snapshot["baselineRevision"] == juce::var(7) && snapshot["projectId"] == juce::var("project-fixture"), "fixed project/revision baseline");
  require(snapshot["recipeVersion"] == juce::var(1) && snapshot["seed"] == juce::var(static_cast<juce::int64>(42)), "recipe provenance");
  require(snapshot["candidates"].size() == 4, "original and three candidates");
  double reference = 0;
  for (int index = 0; index < 4; ++index) {
    const auto id = index == 0 ? juce::String("original") : juce::String::charToString(static_cast<juce::juce_wchar>('a' + index - 1));
    const auto audio = comparison.audio(id);
    require(audio && audio->getNumSamples() == 192000, "identical last-two-bar crop and length");
    require(audio->getSample(0, 0) == 0, "same start position and click-free edge");
    const auto rms = audio->getRMSLevel(0, 0, audio->getNumSamples());
    if (index == 0) reference = rms;
    require(std::abs(rms - reference) < 1e-6, "actual comparison PCM has matched mean energy");
    require(std::abs(static_cast<double>(snapshot["candidates"][index]["matchedRms"]) - rms) < 1e-6, "reported level matches actual PCM");
    require(!juce::JSON::toString(snapshot).contains(folder.getFullPathName()), "snapshot never exposes local audio path");
  }
  const auto a = comparison.audio("a"), b = comparison.audio("b");
  require(std::abs(a->getSample(0, 1000) - b->getSample(0, 1000)) > 0.001, "candidate audio is independent");
  comparison.cancel();
  require(!comparison.audio("a") && !folder.exists(), "cancel releases private cached renders");
  ayotbi::BranchComparison cancelled({3, 6, 2, 42}, plans, "project-fixture", 7);
  require(cancelled.start(inputs()).isEmpty(), "start cancellable comparison");
  cancelled.cancel(); finish(cancelled);
  require(cancelled.snapshot("")["status"] == juce::var("cancelled"), "cancellation never reports ready");
}
