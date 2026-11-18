#pragma once

#include "DesktopController.h"

namespace ayotbi::desktop {

[[nodiscard]] juce::PopupMenu makeMeterMenu(juce::Component&, DesktopController&,
    const project::ProjectSnapshot&, project::Ticks position, bool enabled);

}
