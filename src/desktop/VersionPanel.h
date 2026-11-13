#pragma once
#include "DesktopController.h"
namespace ayotbi::desktop {
[[nodiscard]] std::unique_ptr<juce::Component> createVersionPanel(DesktopController&);
[[nodiscard]] std::unique_ptr<juce::DialogWindow> createVersionWindow(DesktopController&);
}
