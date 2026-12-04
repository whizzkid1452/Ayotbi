#pragma once

#include "project/Project.h"
#include "storage/ProjectStore.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <functional>

namespace ayotbi::desktop {

[[nodiscard]] storage::StoreResult<double> analyzeAudioClipPeak(const juce::File&, const project::AudioClip&,
    const project::AudioAsset&, const std::function<bool()>& cancelled);

}
