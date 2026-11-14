#pragma once

#include <juce_core/juce_core.h>

#include <filesystem>

namespace ayotbi::storage {

inline std::filesystem::path filePath(const juce::File& file)
{
    const auto text = file.getFullPathName().toStdString();
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

inline juce::File juceFile(const std::filesystem::path& path)
{
    const auto text = path.u8string();
    return juce::File(juce::String::fromUTF8(reinterpret_cast<const char*>(text.data()), static_cast<int>(text.size())));
}

}
