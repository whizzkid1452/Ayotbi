#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#if JUCE_MAC
namespace ayotbi::desktop {
void showSamtdiPublishPanel(juce::Component& owner, const juce::File& folder);
}
#endif
