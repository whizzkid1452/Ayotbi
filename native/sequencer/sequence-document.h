#pragma once
#include "sequence-renderer.h"
#include <juce_core/juce_core.h>

namespace ayotbi {
juce::var serializeSequence(const SequenceDocument &document);
bool parseSequence(const juce::var &value, SequenceDocument &document);
bool validSequenceOperation(const juce::var &operation);
juce::Result editSequence(const juce::var &operation, SequenceDocument &document);
} // namespace ayotbi
