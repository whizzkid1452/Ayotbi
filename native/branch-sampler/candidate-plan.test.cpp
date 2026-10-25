#include "candidate-plan.h"
#include <cstdlib>
#include <iostream>
#include <set>

void require(bool value, const char *message) { if (!value) { std::cerr << message << '\n'; std::exit(1); } }
int main() {
  ayotbi::SequenceDocument document;
  document.enabled = true;
  document.pads[3].assetId = std::string(64, 'a');
  document.pads[0].assetId = std::string(64, 'b');
  document.pads[0].steps[0] = 1;
  for (int step = 0; step < 128; step += 2) document.pads[3].steps[step] = 0.9f;
  const auto baseline = document;
  std::array<ayotbi::CandidatePlan, 3> plans, repeated;
  std::string error;
  require(ayotbi::makeCandidatePlans(document, {3, 6, 2, 42}, plans, error), "generate last two bars");
  require(ayotbi::makeCandidatePlans(document, {3, 6, 2, 42}, repeated, error), "repeat recipe seed");
  std::set<std::string> signatures;
  for (int index = 0; index < 3; ++index) {
    require(!plans[index].changes.empty() && plans[index].changes.size() <= 32, "bounded nonempty plans");
    std::string signature;
    for (int change = 0; change < static_cast<int>(plans[index].changes.size()); ++change) {
      const auto &step = plans[index].changes[change];
      require(step.step >= 96 && step.step < 128 && step.velocity >= 0 && step.velocity <= 1, "selected range only");
      require(step.step == repeated[index].changes[change].step && step.velocity == repeated[index].changes[change].velocity, "seed/version reproducibility");
      signature += std::to_string(step.step) + ":" + std::to_string(step.velocity) + ",";
    }
    signatures.insert(signature);
  }
  require(signatures.size() == 3, "three different recipes");
  require(document.pads[0].steps == baseline.pads[0].steps && document.pads[3].steps == baseline.pads[3].steps, "baseline remains untouched");
  for (auto &value : document.pads[3].steps) value = 1;
  require(ayotbi::makeCandidatePlans(document, {3, 0, 8, 1}, plans, error), "uniform pattern fallback");
  for (const auto &plan : plans) require(!plan.changes.empty() && plan.changes.size() <= 128, "uniform variants remain useful");
  require(!ayotbi::makeCandidatePlans(document, {3, 7, 2, 1}, plans, error), "reject overflowing range");
  require(!ayotbi::makeCandidatePlans(document, {0, 0, 1, 1}, plans, error), "require two active steps");
}
