#pragma once

#include "storage/ProjectStore.h"
#include <juce_audio_processors/juce_audio_processors.h>

namespace ayotbi::plugins {

[[nodiscard]] std::string pluginIdentity(const juce::PluginDescription&);
[[nodiscard]] juce::File companionScanner();
[[nodiscard]] juce::File bundledSine();
[[nodiscard]] storage::StoreResult<std::vector<juce::PluginDescription>> scanPlugin(const juce::File& candidate);
[[nodiscard]] storage::StoreResult<std::vector<juce::PluginDescription>> loadCatalogue(const juce::File&);
[[nodiscard]] storage::StoreResult<std::monostate> saveCatalogue(
    const juce::File&, const std::vector<juce::PluginDescription>& scanned);

}
