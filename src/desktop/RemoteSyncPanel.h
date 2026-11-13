#pragma once

#include "DesktopController.h"

namespace ayotbi::desktop {

[[nodiscard]] std::unique_ptr<juce::Component> createRemoteSyncPanel(DesktopController&);
[[nodiscard]] std::unique_ptr<juce::DialogWindow> createRemoteSyncWindow(DesktopController&);

}
