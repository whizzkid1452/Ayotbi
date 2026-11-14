#pragma once
#include "DesktopController.h"
namespace ayotbi::desktop {
[[nodiscard]] std::unique_ptr<juce::Component> createAutomationPanel(DesktopController&);
[[nodiscard]] std::unique_ptr<juce::DialogWindow> createAutomationWindow(DesktopController&);
}
