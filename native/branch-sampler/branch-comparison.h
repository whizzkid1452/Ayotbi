#pragma once
#include "candidate-plan.h"
#include "../render/offline-render.h"
#include <thread>

namespace ayotbi {
class BranchComparison {
public:
  BranchComparison(CandidateRequest, std::array<CandidatePlan, 3>, juce::String projectId,
                   juce::int64 revision);
  ~BranchComparison();
  juce::String start(std::array<OfflineRenderInput, 4>);
  void poll();
  void cancel();
  bool running() const { return worker.joinable() && !done.load(); }
  bool ready() const { return status == "ready"; }
  juce::var snapshot(const juce::String &preview) const;
  juce::var operations(const juce::String &candidateId) const;
  juce::var recipe() const;
  std::shared_ptr<const juce::AudioBuffer<float>> audio(const juce::String &) const;
  void selected() { status = "selected"; }
  juce::String id = juce::Uuid().toString(), projectId;
  juce::int64 baselineRevision;
private:
  void render();
  int indexOf(const juce::String &) const;
  CandidateRequest request;
  std::array<CandidatePlan, 3> plans;
  juce::File folder;
  std::array<std::shared_ptr<OfflineRenderJob>, 4> jobs;
  std::array<std::shared_ptr<juce::AudioBuffer<float>>, 4> buffers;
  std::array<double, 4> levels{}, gains{}, peaks{};
  juce::int64 sourceFrames = 0;
  std::thread worker;
  std::atomic<bool> done{false}, cancelled{false};
  juce::String status = "rendering", message, workerError;
};
} // namespace ayotbi
