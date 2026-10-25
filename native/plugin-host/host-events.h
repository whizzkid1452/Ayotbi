#pragma once
#include <juce_core/juce_core.h>
namespace ayotbi {
void setPluginHostEventDirectory(const juce::File &directory);
void recordPluginHostEvent(const juce::String &event, const juce::String &code, const juce::String &pluginName);
}
