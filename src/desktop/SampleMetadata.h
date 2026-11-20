#pragma once

#include "project/Project.h"

#include <juce_core/juce_core.h>

namespace juce { class PropertiesFile; }

namespace ayotbi::desktop {

struct SampleMetadata {
    juce::StringArray tags;
    std::optional<double> bpm;
    std::optional<project::MusicalKey> key;

    [[nodiscard]] bool empty() const { return tags.isEmpty() && !bpm && !key; }
    bool operator==(const SampleMetadata&) const = default;
};

struct SampleFilter {
    juce::StringArray tags;
    std::optional<double> minimumBpm, maximumBpm;
    std::optional<project::MusicalKey> key;

    [[nodiscard]] bool active() const { return !tags.isEmpty() || minimumBpm || maximumBpm || key; }
    [[nodiscard]] bool matches(const SampleMetadata&) const;
    bool operator==(const SampleFilter&) const = default;
};

struct SampleSearch {
    juce::String query, place;
    SampleFilter filter;
    bool operator==(const SampleSearch&) const = default;
};

using SampleSearches = std::map<juce::String, SampleSearch>;
[[nodiscard]] SampleSearches readSampleSearches(const juce::PropertiesFile&);
[[nodiscard]] bool writeSampleSearches(juce::PropertiesFile&, const SampleSearches&);

using SampleLibrary = std::map<juce::String, SampleMetadata>;
[[nodiscard]] SampleLibrary readSampleLibrary(const juce::PropertiesFile&);
[[nodiscard]] bool writeSampleLibrary(juce::PropertiesFile&, const SampleLibrary&);
[[nodiscard]] juce::StringArray sampleTags(const juce::String&);
[[nodiscard]] std::optional<double> sampleBpm(const juce::String&);
[[nodiscard]] juce::String sampleKeyLabel(const project::MusicalKey&);
[[nodiscard]] juce::StringArray sampleKeyChoices();
[[nodiscard]] std::optional<project::MusicalKey> sampleKeyAt(int index);
[[nodiscard]] int sampleKeyIndex(const std::optional<project::MusicalKey>&);

}
