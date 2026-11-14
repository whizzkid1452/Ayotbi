#pragma once
#include "DesktopController.h"
#include "TrackSelection.h"
namespace ayotbi::desktop {
[[nodiscard]] std::unique_ptr<juce::Component> createRoutingPanel(DesktopController&, TrackSelection = {});
[[nodiscard]] std::unique_ptr<juce::DialogWindow> createRoutingWindow(DesktopController&);
}
