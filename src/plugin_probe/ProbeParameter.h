#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <cmath>
#include <optional>

namespace ayotbi::probe {

struct ProbeParameter {
    juce::HostedAudioProcessorParameter* parameter;
    float value;
};

inline std::optional<ProbeParameter> selectProbeParameter(juce::AudioPluginInstance& instance)
{
    for (int index = 0; index < instance.getParameters().size(); ++index) {
        auto* parameter = instance.getHostedParameter(index);
        if (!parameter || !parameter->isAutomatable() || parameter == instance.getBypassParameter()) continue;

        const float target = parameter->getValue() < 0.5f ? 0.75f : 0.25f;
        if (!parameter->isDiscrete()) return ProbeParameter { parameter, target };

        const int steps = parameter->getNumSteps();
        if (steps < 2) continue;
        const double intervals = steps - 1;
        return ProbeParameter { parameter, static_cast<float>(std::round(target * intervals) / intervals) };
    }
    return {};
}

}
