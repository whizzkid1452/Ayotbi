#pragma once
#include "DesktopController.h"
#include "TrackSelection.h"
namespace ayotbi::desktop {
[[nodiscard]] std::unique_ptr<juce::Component> createRenderPanel(DesktopController&);
[[nodiscard]] std::unique_ptr<juce::Component> createTrackRenderPanel(DesktopController&, TrackSelection,
    std::function<void(project::Id)> showClip);
}
