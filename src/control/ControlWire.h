#pragma once

#include <juce_core/juce_core.h>
#include <nlohmann/json.hpp>

#include <functional>

namespace ayotbi::control {

using Json = nlohmann::json;
using StopRequested = std::function<bool()>;
inline constexpr int protocolVersion = 1;
inline constexpr int responseTimeoutMs = 30000;

[[nodiscard]] juce::File sessionDirectory();
[[nodiscard]] std::string secureToken();
void writePrivateJson(const juce::File&, const Json&);
[[nodiscard]] Json readSession(const juce::File&);
[[nodiscard]] Json readFrame(juce::StreamingSocket&, int timeoutMs, const StopRequested& = {});
void writeFrame(juce::StreamingSocket&, const Json&, const StopRequested& = {});
[[nodiscard]] Json rpcError(const Json& id, int code, std::string name, std::string message);

}
