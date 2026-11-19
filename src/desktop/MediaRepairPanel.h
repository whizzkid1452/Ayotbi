#pragma once

#include "DesktopController.h"

namespace ayotbi::desktop {

[[nodiscard]] std::unique_ptr<juce::Component> createMediaRepairPanel(DesktopController&);
std::unique_ptr<juce::Component> createUnusedMediaPanel(DesktopController&);

}
