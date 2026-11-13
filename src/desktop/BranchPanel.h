#pragma once
#include "DesktopController.h"
namespace ayotbi::desktop {
[[nodiscard]] std::unique_ptr<juce::Component> createBranchPanel(DesktopController&);
[[nodiscard]] std::unique_ptr<juce::DialogWindow> createBranchWindow(DesktopController&);
}
