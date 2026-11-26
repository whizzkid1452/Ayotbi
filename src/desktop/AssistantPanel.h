#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>
#include <string>

namespace ayotbi::desktop {

[[nodiscard]] std::unique_ptr<juce::Component> makeAssistantPanel(std::string session);

}
