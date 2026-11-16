#pragma once

#include <juce_events/juce_events.h>
#include <juce_core/juce_core.h>

namespace ayotbi::desktop::testing {
// Builds a demo project with a recorded version and an uncommitted edit, then writes PNG snapshots of the
// workspace at the supported window sizes. Used for visual review of layout changes.
[[nodiscard]] std::unique_ptr<juce::Timer> startUiSnapshot(juce::File output, std::function<void(bool, juce::String)> completion);
}
