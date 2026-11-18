#pragma once

// Internal serialization declarations. JSON is not part of the public model API.
#include "Project.h"
#include <nlohmann/json_fwd.hpp>

namespace ayotbi::project {
namespace detail {
[[nodiscard]] nlohmann::json parseCheckedJson(std::string_view);
}

void to_json(nlohmann::json&, const Track&);
void to_json(nlohmann::json&, const TrackFolder&);
void to_json(nlohmann::json&, const AudioAsset&);
void to_json(nlohmann::json&, const AudioClip&);
void to_json(nlohmann::json&, const Pattern&);
void to_json(nlohmann::json&, const MidiClip&);
void to_json(nlohmann::json&, const Plugin&);
void to_json(nlohmann::json&, const Route&);
void to_json(nlohmann::json&, const AutomationLane&);
void from_json(const nlohmann::json&, AutomationLane&);
void to_json(nlohmann::json&, const TempoPoint&);
void to_json(nlohmann::json&, const TimeSignature&);
void to_json(nlohmann::json&, const TimelineMarker&);
void to_json(nlohmann::json&, const TakeGroup&);
}
