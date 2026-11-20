#pragma once

#include "Timeline.h"

namespace ayotbi::desktop {

[[nodiscard]] std::unique_ptr<juce::Component> createTakePanel(DesktopController&, Timeline&,
    const project::Id& group = {}, const project::Id& take = {});

}
