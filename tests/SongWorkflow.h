#pragma once

#include <juce_events/juce_events.h>

namespace ayotbi::desktop::testing {

std::unique_ptr<juce::Timer> startSongWorkflow(std::function<void(bool, juce::String)> completion);

}
