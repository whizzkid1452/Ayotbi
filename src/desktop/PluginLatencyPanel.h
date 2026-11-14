#pragma once
#include "DesktopController.h"
namespace ayotbi::desktop {
[[nodiscard]] std::unique_ptr<juce::Component> createPluginLatencyPanel(DesktopController&);
[[nodiscard]] std::unique_ptr<juce::DialogWindow> createPluginLatencyWindow(DesktopController&);
}
