#include "host-events.h"
#include <mutex>
#include <sys/stat.h>
namespace ayotbi {
namespace { std::mutex eventMutex; juce::File eventDirectory; }
void setPluginHostEventDirectory(const juce::File &directory) { const std::lock_guard<std::mutex> lock(eventMutex); eventDirectory = directory.getChildFile("host-events"); }
void recordPluginHostEvent(const juce::String &event, const juce::String &code, const juce::String &pluginName) {
  const std::lock_guard<std::mutex> lock(eventMutex);
  if (eventDirectory == juce::File() || eventDirectory.createDirectory().failed()) return;
  ::chmod(eventDirectory.getFullPathName().toRawUTF8(), 0700);
  const auto file = eventDirectory.getChildFile("failures.json"); juce::var entries;
  if (file.getSize() <= 65536) entries = juce::JSON::parse(file);
  if (!entries.isArray()) entries = juce::Array<juce::var>();
  auto *fields = new juce::DynamicObject(); fields->setProperty("event", event); fields->setProperty("code", code);
  fields->setProperty("plugin", pluginName.substring(0, 120)); fields->setProperty("at", juce::Time::getCurrentTime().toISO8601(true));
  entries.append(juce::var(fields)); while (entries.size() > 128) entries.getArray()->remove(0);
  const auto pending = eventDirectory.getChildFile("failures.pending.json");
  if (pending.replaceWithText(juce::JSON::toString(entries, true))) { ::chmod(pending.getFullPathName().toRawUTF8(), 0600); pending.moveFileTo(file); }
}
}
