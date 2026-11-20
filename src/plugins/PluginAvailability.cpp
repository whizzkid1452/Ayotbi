#include "PluginCatalogue.h"

namespace ayotbi::plugins {

std::set<project::Id> missingVst3Instances(const project::Project& source,
    const std::map<std::string, juce::PluginDescription>& registry)
{
    std::set<project::Id> missing;
    for (const auto& [id, plugin] : source.plugins) {
        if (plugin.format != project::PluginFormat::vst3) continue;
        const auto match = registry.find(plugin.identifier);
        if (match == registry.end() || match->second.pluginFormatName != "VST3") {
            missing.insert(id);
            continue;
        }

        const auto& location = match->second.fileOrIdentifier;
        if (juce::File::isAbsolutePath(location) && !juce::File(location).exists()) missing.insert(id);
    }
    return missing;
}

}
