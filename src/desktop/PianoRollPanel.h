#pragma once
#include "PianoRoll.h"
namespace ayotbi::desktop {
[[nodiscard]] std::unique_ptr<juce::Component> createPianoRollPanel(
    DesktopController&, project::Id, std::set<project::Id> comparison = {},
    const ShortcutSettings& = ShortcutSettings::defaults());
[[nodiscard]] std::unique_ptr<juce::DialogWindow> createPianoRollWindow(DesktopController&, project::Id clipId = {},
    const ShortcutSettings& = ShortcutSettings::defaults());
}
