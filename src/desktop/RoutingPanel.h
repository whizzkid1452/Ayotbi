#pragma once
#include "DesktopController.h"
namespace ayotbi::desktop {
[[nodiscard]] std::unique_ptr<juce::Component> createRoutingPanel(DesktopController&);
[[nodiscard]] std::unique_ptr<juce::DialogWindow> createRoutingWindow(DesktopController&);
}
