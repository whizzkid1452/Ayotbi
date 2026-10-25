#pragma once
#include "intent-lock-guard.h"
#include "../sequencer/sequence-renderer.h"
#include <juce_core/juce_core.h>

namespace ayotbi {
IntentTopology intentTopology(const SequenceDocument &sequence);
juce::var serializeIntentLocks(const std::vector<IntentTarget> &locks);
bool parseIntentLocks(const juce::var &value, const IntentTopology &topology, std::vector<IntentTarget> &locks);
bool validIntentLockOperation(const juce::var &operation);
IntentTarget intentTargetFromVar(const juce::var &value);
IntentEffect classifyIntentEffect(const juce::var &operation, const juce::var &mixerSnapshot = {});
IntentGuardResult checkIntentCheckpoint(const juce::var &current, const juce::var &target);
juce::String intentGuardMessage(IntentGuardResult result);
} // namespace ayotbi
