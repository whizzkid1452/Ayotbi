#pragma once
#include "DesktopController.h"
#include "TrackSelection.h"
namespace ayotbi::desktop {
[[nodiscard]] std::unique_ptr<juce::Component> createMixerPanel(DesktopController&, TrackSelection, std::function<void()> openRouting);
}
