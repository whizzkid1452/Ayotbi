#pragma once

#include "DesktopController.h"

namespace ayotbi::desktop {

[[nodiscard]] std::unique_ptr<juce::Component> createReviewListPanel(DesktopController&);
[[nodiscard]] std::unique_ptr<juce::DialogWindow> createReviewListWindow(DesktopController&);

}
