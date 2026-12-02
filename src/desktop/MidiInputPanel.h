#pragma once
#include "DesktopController.h"
#include "TrackSelection.h"
#include "ShortcutSettings.h"

namespace ayotbi::desktop {
[[nodiscard]] std::unique_ptr<juce::Component> createMidiInputPanel(DesktopController&, TrackSelection = {},
    const ShortcutSettings& = ShortcutSettings::defaults());
}
