#pragma once

#include "DesktopController.h"
#include "TrackSelection.h"

namespace ayotbi::desktop {
[[nodiscard]] std::unique_ptr<juce::Component> createAudioInputPanel(DesktopController&, TrackSelection = {},
    std::function<std::vector<project::Id>()> armed = {}, std::function<project::Id()> armedMidi = {});
}
