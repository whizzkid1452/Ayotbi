#pragma once

#include <juce_events/juce_events.h>

namespace ayotbi::desktop::testing {
[[nodiscard]] std::unique_ptr<juce::Timer> startSourceControlWorkflow(std::function<void(bool, juce::String)> completion);
}
