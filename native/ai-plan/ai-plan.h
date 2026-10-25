#pragma once
#include <juce_core/juce_core.h>
#include <vector>

namespace ayotbi {
// 클라우드 계획과 후보 선택이 공유하는 허용 목록. 메타데이터를 검증한 뒤 실제 명령만 반환한다.
bool validAiPlan(const juce::var &plan);
juce::String prepareAiOperations(const juce::var &plan, const juce::var &snapshot,
                                  std::vector<juce::var> &operations);
} // namespace ayotbi
