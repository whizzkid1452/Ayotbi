#pragma once

#include "DesktopController.h"

namespace ayotbi::desktop {
[[nodiscard]] std::unique_ptr<juce::Component> createVersionReviewPanel(DesktopController&, version::Author);
[[nodiscard]] std::unique_ptr<juce::DialogWindow> createVersionReviewWindow(DesktopController&, version::Author);
}
