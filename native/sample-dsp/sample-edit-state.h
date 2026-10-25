#pragma once
#include "sample-dsp.h"
#include <juce_core/juce_core.h>

namespace ayotbi {
juce::var sampleEditsState(const SampleEdits &edits);
bool readSampleEdits(const juce::var &value, SampleEdits &edits);
} // namespace ayotbi
