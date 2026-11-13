#pragma once
#include "DesktopController.h"
namespace ayotbi::desktop {
[[nodiscard]] std::unique_ptr<juce::Component> createAutomationPanel(DesktopController&,
    std::function<void(project::Id)> showLane = {});
[[nodiscard]] std::unique_ptr<juce::DialogWindow> createAutomationWindow(DesktopController&);
}
