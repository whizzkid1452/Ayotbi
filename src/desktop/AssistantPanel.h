#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace ayotbi::desktop {

[[nodiscard]] bool assistantRuntimeAvailable();
[[nodiscard]] std::unique_ptr<juce::Component> makeAssistantPanel(std::string session, const juce::File& controlDirectory, const juce::String& workspaceKey,
    std::uint64_t revision, std::function<nlohmann::json()> readContext);
void assistantProjectChanged(juce::Component* panel, std::uint64_t revision);

}
