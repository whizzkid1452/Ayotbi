#pragma once
#include <cmath>
#include <juce_core/juce_core.h>
namespace ayotbi {
inline juce::var emptyAssetMetadata() {
  auto *rights = new juce::DynamicObject();
  rights->setProperty("basis", "unknown");
  rights->setProperty("reference", "");
  auto *metadata = new juce::DynamicObject();
  metadata->setProperty("sourceBpm", juce::var());
  metadata->setProperty("rights", juce::var(rights));
  return juce::var(metadata);
}
inline bool validAssetMetadataValue(const juce::var &value) {
  const auto *fields = value.getDynamicObject();
  const auto *rights = value["rights"].getDynamicObject();
  const auto bpm = value["sourceBpm"];
  const auto basis = value["rights"]["basis"].toString();
  return fields && fields->getProperties().size() == 2 && fields->hasProperty("sourceBpm") &&
         fields->hasProperty("rights") && rights && rights->getProperties().size() == 2 &&
         rights->hasProperty("basis") && rights->hasProperty("reference") &&
         value["rights"]["basis"].isString() && value["rights"]["reference"].isString() &&
         value["rights"]["reference"].toString().length() <= 1024 &&
         (basis == "unknown" || basis == "generated" || basis == "user-provided" ||
          basis == "licensed") &&
         (basis == "unknown" || value["rights"]["reference"].toString().trim().isNotEmpty()) &&
         (bpm.isVoid() || ((bpm.isInt() || bpm.isInt64() || bpm.isDouble()) &&
                           std::isfinite(static_cast<double>(bpm)) &&
                           static_cast<double>(bpm) >= 20 && static_cast<double>(bpm) <= 300));
}
} // namespace ayotbi
