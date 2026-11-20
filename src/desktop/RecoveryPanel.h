#pragma once

#include "DesktopController.h"

namespace ayotbi::desktop {
[[nodiscard]] std::unique_ptr<juce::FileChooser> chooseInterruptedRecording(juce::Component&, DesktopController&);
[[nodiscard]] std::unique_ptr<juce::Component> createRecoveryPanel(DesktopController&);
}
