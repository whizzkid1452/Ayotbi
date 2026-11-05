#pragma once

#include "storage/ProjectStore.h"
#include <juce_audio_formats/juce_audio_formats.h>

namespace ayotbi::desktop {

struct ImportedAudio {
    std::string hash;
    project::AudioAsset asset;
    std::string name;
};

// Blocking worker operation. Decode in fixed blocks, retain the original sample
// rate, and publish only a completed PCM WAV to the content store.
[[nodiscard]] storage::StoreResult<ImportedAudio> importAudio(
    const juce::File& source, const juce::File& scratchFolder,
    storage::ProjectStore&, const std::function<bool()>& cancelled = {});

}
