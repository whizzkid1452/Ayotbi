#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <string>

namespace ayotbi::engine {

[[nodiscard]] inline juce::HostedAudioProcessorParameter* findPluginParameter(
    juce::AudioPluginInstance& plugin, const std::string& id)
{
    for (int index = 0; index < plugin.getParameters().size(); ++index) {
        auto* parameter = plugin.getHostedParameter(index);
        if (parameter && parameter->getParameterID().toStdString() == id) return parameter;
    }

    return nullptr;
}

}
