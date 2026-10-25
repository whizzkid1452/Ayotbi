#include "branch-comparison.h"
#include <cmath>
#include <sys/stat.h>

namespace ayotbi {
namespace {
juce::var object(std::initializer_list<std::pair<juce::String, juce::var>> values) {
  auto *entry = new juce::DynamicObject();
  for (const auto &[key, value] : values) entry->setProperty(key, value);
  return entry;
}
}
BranchComparison::BranchComparison(CandidateRequest request, std::array<CandidatePlan, 3> plans,
                                   juce::String projectId, juce::int64 revision)
    : projectId(std::move(projectId)), baselineRevision(revision), request(request), plans(std::move(plans)),
      folder(juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("ayotbi-branch-" + id)) {}
BranchComparison::~BranchComparison() {
  cancel();
  if (worker.joinable()) worker.join();
  jobs = {};
  folder.deleteRecursively();
}
juce::String BranchComparison::start(std::array<OfflineRenderInput, 4> inputs) {
  sourceFrames = inputs[0].source ? inputs[0].source->lengthFrames() : inputs[0].samples.getNumSamples();
  const auto comparisonFrames = std::llround(sourceFrames * request.barCount / 8.0);
  if (comparisonFrames <= 0 || comparisonFrames > (192 * 1024 * 1024) / (4 * 2 * static_cast<int>(sizeof(float))))
    return juce::String::fromUTF8("후보 비교용 소리 보관 한도 192MiB를 넘습니다.");
  if (sourceFrames <= 0) return juce::String::fromUTF8("비교할 패턴이 없습니다.");
  if (folder.createDirectory().failed()) return juce::String::fromUTF8("후보 비교 파일을 준비하지 못했습니다.");
  chmod(folder.getFullPathName().toRawUTF8(), 0700);
  for (int index = 0; index < 4; ++index) {
    jobs[index] = prepareOfflineRender(std::move(inputs[index]), message);
    if (!jobs[index]) { status = "failed"; return message; }
  }
  worker = std::thread([this] { render(); done.store(true); });
  return {};
}
void BranchComparison::cancel() {
  cancelled.store(true);
  for (auto &job : jobs) if (job) job->cancel();
  if (status != "selected") status = "cancelled";
  if (!worker.joinable()) { buffers = {}; folder.deleteRecursively(); }
}
void BranchComparison::poll() {
  if (!worker.joinable() || !done.load()) return;
  worker.join();
  jobs = {}; // VST3 instances are destroyed on the message thread.
  if (!cancelled.load()) {
    status = workerError.isEmpty() ? "ready" : "failed";
    message = workerError;
  }
  if (cancelled.load() || workerError.isNotEmpty()) { buffers = {}; folder.deleteRecursively(); }
}
void BranchComparison::render() {
  try {
    for (int index = 0; index < 4; ++index) {
      if (cancelled.load()) return;
      const auto file = folder.getChildFile(juce::String(index) + ".wav");
      const auto result = jobs[index]->render(file);
      if (!result.succeeded) { workerError = result.message; return; }
      chmod(file.getFullPathName().toRawUTF8(), 0600);
      juce::WavAudioFormat wav;
      std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(file.createInputStream().release(), true));
      if (!reader || reader->numChannels != 2) { workerError = "WAV 비교 파일을 읽지 못했습니다."; return; }
      // Musical length is supplied separately from the tail in each prepared source.
      const auto first = static_cast<juce::int64>(std::llround(sourceFrames * request.startBar / 8.0));
      const auto end = static_cast<juce::int64>(std::llround(sourceFrames * (request.startBar + request.barCount) / 8.0));
      const auto frames = static_cast<int>(end - first);
      if (frames <= 0 || end > reader->lengthInSamples) { workerError = "비교할 마디 길이가 올바르지 않습니다."; return; }
      auto buffer = std::make_shared<juce::AudioBuffer<float>>(2, frames);
      if (!reader->read(buffer.get(), 0, frames, first, true, true)) { workerError = "후보 오디오를 읽지 못했습니다."; return; }
      const int fade = std::min(240, frames / 2);
      for (int channel = 0; channel < 2; ++channel) {
        buffer->applyGainRamp(channel, 0, fade, 0, 1);
        buffer->applyGainRamp(channel, frames - fade, fade, 1, 0);
      }
      double energy = 0;
      for (int channel = 0; channel < 2; ++channel)
        for (int frame = 0; frame < frames; ++frame) {
          const auto value = buffer->getSample(channel, frame);
          energy += static_cast<double>(value) * value;
          peaks[index] = std::max(peaks[index], static_cast<double>(std::abs(value)));
        }
      levels[index] = std::sqrt(energy / (2 * frames));
      if (!std::isfinite(levels[index]) || levels[index] < 1e-8) { workerError = "무음인 비교 결과가 있습니다. 소리가 있는 패턴으로 다시 만들어 주세요."; return; }
      buffers[index] = std::move(buffer);
    }
    const double target = std::min(0.12589254117941673, *std::min_element(levels.begin(), levels.end()));
    for (int index = 0; index < 4; ++index) {
      gains[index] = target / levels[index];
      buffers[index]->applyGain(static_cast<float>(gains[index]));
    }
  } catch (const std::exception &) { workerError = "후보 오디오를 준비할 메모리나 저장 공간이 부족합니다."; }
}
int BranchComparison::indexOf(const juce::String &candidateId) const {
  if (candidateId == "original") return 0;
  for (int index = 0; index < 3; ++index) if (candidateId == juce::String(plans[index].id)) return index + 1;
  return -1;
}
std::shared_ptr<const juce::AudioBuffer<float>> BranchComparison::audio(const juce::String &candidateId) const {
  const auto index = indexOf(candidateId);
  return ready() && index >= 0 ? buffers[index] : nullptr;
}
juce::var BranchComparison::operations(const juce::String &candidateId) const {
  const auto index = indexOf(candidateId);
  if (index < 1) return {};
  juce::Array<juce::var> operations;
  for (const auto &change : plans[index - 1].changes)
    operations.add(object({{"type", "sequence.setStep"}, {"padIndex", request.padIndex}, {"step", change.step}, {"velocity", change.velocity}}));
  return operations;
}
juce::var BranchComparison::snapshot(const juce::String &preview) const {
  juce::Array<juce::var> candidates;
  if (ready() || status == "selected")
    for (int index = 0; index < 4; ++index)
      candidates.add(object({{"candidateId", index == 0 ? juce::String("original") : juce::String(plans[index - 1].id)},
                            {"title", index == 0 ? juce::String::fromUTF8("원래 패턴") : juce::String::fromUTF8(plans[index - 1].title.c_str())},
                            {"changeCount", index == 0 ? 0 : static_cast<int>(plans[index - 1].changes.size())},
                            {"frames", buffers[index] ? buffers[index]->getNumSamples() : 0},
                            {"rms", levels[index]}, {"matchedRms", levels[index] * gains[index]},
                            {"comparisonGain", gains[index]}, {"peak", peaks[index]}}));
  return object({{"branchId", id}, {"projectId", projectId}, {"baselineRevision", baselineRevision},
                 {"recipeVersion", candidateRecipeVersion}, {"seed", static_cast<juce::int64>(request.seed)},
                 {"padIndex", request.padIndex}, {"startBar", request.startBar}, {"barCount", request.barCount},
                 {"status", status}, {"message", message}, {"preview", preview}, {"candidates", candidates}});
}
juce::var BranchComparison::recipe() const {
  return object({{"recipeVersion", candidateRecipeVersion}, {"seed", static_cast<juce::int64>(request.seed)},
                 {"padIndex", request.padIndex}, {"startBar", request.startBar}, {"barCount", request.barCount},
                 {"projectId", projectId}, {"baselineRevision", baselineRevision}});
}
} // namespace ayotbi
