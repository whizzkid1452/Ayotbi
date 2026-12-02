#pragma once
#include "DesktopController.h"
#include "ShortcutSettings.h"
namespace ayotbi::desktop {
[[nodiscard]] std::unique_ptr<juce::Component> createAutomationPanel(DesktopController&,
    std::function<void(project::Id)> showLane = {}, const ShortcutSettings& = ShortcutSettings::defaults());
[[nodiscard]] std::unique_ptr<juce::DialogWindow> createAutomationWindow(DesktopController&);
}
