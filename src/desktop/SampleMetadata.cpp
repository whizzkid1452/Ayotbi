#include "SampleMetadata.h"

#include <juce_data_structures/juce_data_structures.h>

namespace ayotbi::desktop {
namespace {

constexpr auto preferenceKey = "sampleLibraryMetadata";
constexpr auto searchKey = "sampleSearches";
constexpr const char* noteNames[] { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };

}

bool SampleFilter::matches(const SampleMetadata& sample) const
{
    for (const auto& tag : tags)
        if (!sample.tags.contains(tag, true)) return false;

    if (minimumBpm && (!sample.bpm || *sample.bpm < *minimumBpm)) return false;
    if (maximumBpm && (!sample.bpm || *sample.bpm > *maximumBpm)) return false;
    return !key || key == sample.key;
}

juce::StringArray sampleTags(const juce::String& input)
{
    auto tags = juce::StringArray::fromTokens(input, ",", {});
    tags.trim();
    tags.removeEmptyStrings();
    tags.removeDuplicates(true);
    return tags;
}

std::optional<double> sampleBpm(const juce::String& input)
{
    const auto text = input.trim();
    if (text.isEmpty() || !text.containsOnly("0123456789.") || text.indexOfChar('.') != text.lastIndexOfChar('.'))
        return {};

    const auto value = text.getDoubleValue();
    return value >= project::minSampleBpm && value <= project::maxSampleBpm ? std::optional(value) : std::nullopt;
}

juce::String sampleKeyLabel(const project::MusicalKey& key)
{
    if (key.root < 0 || key.root >= static_cast<int>(std::size(noteNames))) return {};

    return juce::String(noteNames[key.root]) + juce::String::fromUTF8(key.scale == project::Scale::naturalMinor ? " 단조" : " 장조");
}

juce::StringArray sampleKeyChoices()
{
    juce::StringArray names { juce::String::fromUTF8("지정하지 않음") };
    for (int index = 1; index <= 24; ++index) names.add(sampleKeyLabel(*sampleKeyAt(index)));
    return names;
}

std::optional<project::MusicalKey> sampleKeyAt(int index)
{
    if (index < 1 || index > 24) return {};

    return project::MusicalKey { (index - 1) % 12, index <= 12 ? project::Scale::major : project::Scale::naturalMinor };
}

int sampleKeyIndex(const std::optional<project::MusicalKey>& key)
{
    if (!key || key->root < 0 || key->root > 11) return 0;
    if (key->scale == project::Scale::major) return key->root + 1;
    if (key->scale == project::Scale::naturalMinor) return key->root + 13;
    return 0;
}

SampleSearches readSampleSearches(const juce::PropertiesFile& settings)
{
    SampleSearches searches;
    const auto data = juce::JSON::parse(settings.getValue(searchKey));
    const auto* entries = data.getArray();
    if (!entries) return searches;

    for (const auto& entry : *entries) {
        const auto name = entry.getProperty("name", {}).toString().trim();
        const auto place = entry.getProperty("place", {}).toString();
        if (name.isEmpty() || (place != "favourites" && place != "recent" && !juce::File::isAbsolutePath(place))) continue;

        const auto low = entry.getProperty("minimumBpm", {});
        const auto high = entry.getProperty("maximumBpm", {});
        const auto keyIndex = entry.getProperty("key", 0);
        SampleFilter filter { sampleTags(entry.getProperty("tags", {}).toString()), sampleBpm(low.toString()),
            sampleBpm(high.toString()), sampleKeyAt(static_cast<int>(keyIndex)) };
        if ((!low.isVoid() && !filter.minimumBpm) || (!high.isVoid() && !filter.maximumBpm)
            || (filter.minimumBpm && filter.maximumBpm && *filter.minimumBpm > *filter.maximumBpm)
            || !keyIndex.isInt() || (static_cast<int>(keyIndex) != 0 && !filter.key)) continue;

        searches.insert_or_assign(name, SampleSearch { entry.getProperty("query", {}).toString(), place, std::move(filter) });
    }
    return searches;
}

bool writeSampleSearches(juce::PropertiesFile& settings, const SampleSearches& searches)
{
    juce::Array<juce::var> entries;
    for (const auto& [name, search] : searches) {
        juce::DynamicObject::Ptr entry = new juce::DynamicObject;
        entry->setProperty("name", name);
        entry->setProperty("query", search.query);
        entry->setProperty("place", search.place);
        entry->setProperty("tags", search.filter.tags.joinIntoString(", "));
        entry->setProperty("key", sampleKeyIndex(search.filter.key));
        if (search.filter.minimumBpm) entry->setProperty("minimumBpm", *search.filter.minimumBpm);
        if (search.filter.maximumBpm) entry->setProperty("maximumBpm", *search.filter.maximumBpm);
        entries.add(juce::var(entry.get()));
    }
    const auto previous = settings.getValue(searchKey);
    const bool hadSavedSearches = settings.containsKey(searchKey);
    settings.setValue(searchKey, juce::JSON::toString(juce::var(entries), true));
    if (settings.saveIfNeeded()) return true;

    if (hadSavedSearches) settings.setValue(searchKey, previous);
    else settings.removeValue(searchKey);
    return false;
}

SampleLibrary readSampleLibrary(const juce::PropertiesFile& settings)
{
    const auto document = juce::JSON::parse(settings.getValue(preferenceKey));
    const auto* items = document.getArray();
    SampleLibrary library;
    if (!items) return library;

    for (const auto& entry : *items) {
        const auto* properties = entry.getDynamicObject();
        if (!properties) continue;

        const auto path = properties->getProperty("path").toString();
        if (!juce::File::isAbsolutePath(path)) continue;

        SampleMetadata sample;
        const auto storedTags = properties->getProperty("tags");
        if (const auto* tags = storedTags.getArray()) {
            for (const auto& tag : *tags) {
                if (!tag.isString()) continue;

                const auto text = tag.toString().trim();
                if (text.isNotEmpty() && !sample.tags.contains(text, true)) sample.tags.add(text);
            }
        }
        sample.bpm = sampleBpm(properties->getProperty("bpm").toString());
        const auto key = properties->getProperty("key");
        if (key.isInt()) sample.key = sampleKeyAt(static_cast<int>(key));
        if (!sample.empty()) library.insert_or_assign(path, std::move(sample));
    }
    return library;
}

bool writeSampleLibrary(juce::PropertiesFile& settings, const SampleLibrary& library)
{
    juce::Array<juce::var> items;
    for (const auto& [path, sample] : library) {
        auto object = juce::DynamicObject::Ptr(new juce::DynamicObject);
        object->setProperty("path", path);
        if (!sample.tags.isEmpty()) {
            juce::Array<juce::var> tags;
            for (const auto& tag : sample.tags) tags.add(tag);

            object->setProperty("tags", tags);
        }
        if (sample.bpm) object->setProperty("bpm", *sample.bpm);
        if (sample.key) object->setProperty("key", sampleKeyIndex(sample.key));
        items.add(juce::var(object.get()));
    }
    settings.setValue(preferenceKey, juce::JSON::toString(juce::var(items), true));
    return settings.saveIfNeeded();
}

}
