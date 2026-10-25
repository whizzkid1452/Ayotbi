#include "candidate-plan.h"
#include <algorithm>

namespace ayotbi {
bool makeCandidatePlans(const SequenceDocument &document, const CandidateRequest &request,
                        std::array<CandidatePlan, 3> &plans, std::string &error) {
  error.clear();
  if (!document.enabled || request.padIndex < 0 || request.padIndex >= sequencePadCount ||
      request.startBar < 0 || request.barCount < 1 || request.startBar + request.barCount > 8) {
    error = "패턴 모드와 8마디 안의 범위를 선택해 주세요."; return false;
  }
  const auto &pad = document.pads[request.padIndex];
  const int first = request.startBar * 16, count = request.barCount * 16;
  std::vector<float> original(pad.steps.begin() + first, pad.steps.begin() + first + count);
  if (pad.assetId.empty() || std::count_if(original.begin(), original.end(), [](float v) { return v > 0; }) < 2) {
    error = "선택한 범위에 소리가 있는 스텝을 두 개 이상 넣어 주세요."; return false;
  }
  std::array<std::vector<float>, 3> variants{original, original, original};
  int ordinal = 0;
  for (int step = 0; step < count; ++step)
    if (original[step] > 0 && (ordinal++ % 2) != static_cast<int>(request.seed % 2)) variants[0][step] = 0;
  const int shift = 1 + request.seed % 3;
  for (int step = 0; step < count; ++step) variants[1][(step + shift) % count] = original[step];
  for (int step = 0; step < count; ++step) {
    const auto source = (step / 16) * 16 + step % 8;
    variants[2][step] = original[source];
    if (variants[2][step] == 0 && step % 4 == static_cast<int>(request.seed % 4)) variants[2][step] = 0.55f;
  }
  for (int index = 0; index < 3; ++index) {
    // Uniform patterns can be invariant under rotation/repetition. Accent them
    // deterministically so all three recipes remain distinct and audible.
    auto duplicate = [&] {
      if (variants[index] == original) return true;
      for (int previous = 0; previous < index; ++previous)
        if (variants[index] == variants[previous]) return true;
      return false;
    };
    if (duplicate()) {
      variants[index] = original;
      int accent = 0;
      for (auto &value : variants[index])
        if (value > 0) value = std::min(value, (accent++ % 2 == 0 ? 0.42f : 0.73f) - index * 0.08f);
      if (duplicate()) {
        const auto active = std::find_if(variants[index].begin(), variants[index].end(), [](float v) { return v > 0; });
        *active = 0.2f + index * 0.17f;
      }
    }
    plans[index] = {std::string(1, static_cast<char>('a' + index)),
                   index == 0 ? "여백 만들기" : index == 1 ? "박자 옮기기" : "반복과 채우기", {}};
    for (int step = 0; step < count; ++step)
      if (variants[index][step] != original[step]) plans[index].changes.push_back({first + step, variants[index][step]});
  }
  return true;
}
} // namespace ayotbi
