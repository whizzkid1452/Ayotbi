#pragma once

#include "project/Project.h"

#include <tracktion_engine/tracktion_engine.h>

namespace ayotbi::engine {

class PreparedWarpAudio {
public:
    explicit PreparedWarpAudio(tracktion::engine::Engine& engine) : engine_(engine) {}
    ~PreparedWarpAudio();
    const juce::File& file() const { return audio_.getFile(); }

private:
    tracktion::engine::Engine& engine_;
    juce::TemporaryFile audio_ { juce::String(".wav") };
};

[[nodiscard]] std::shared_ptr<PreparedWarpAudio> prepareWarpAudio(tracktion::engine::Engine&,
    const project::Project&, const project::AudioClip&, juce::AudioFormatReader&);

}
