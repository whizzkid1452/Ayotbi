#pragma once

#include "Timeline.h"

namespace ayotbi::desktop {

[[nodiscard]] std::unique_ptr<juce::Component> createTakePanel(DesktopController&, Timeline&);

}
