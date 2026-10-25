#pragma once
#include "../sequencer/sequence-renderer.h"
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace ayotbi {
struct CandidateStep { int step; float velocity; };
struct CandidatePlan {
  std::string id, title;
  std::vector<CandidateStep> changes;
};
struct CandidateRequest {
  int padIndex = 0, startBar = 0, barCount = 2;
  std::uint32_t seed = 1;
};
// Versioned recipes modify only the requested pad and sixteenth-note range.
constexpr int candidateRecipeVersion = 1;
bool makeCandidatePlans(const SequenceDocument &, const CandidateRequest &,
                        std::array<CandidatePlan, 3> &, std::string &error);
} // namespace ayotbi
