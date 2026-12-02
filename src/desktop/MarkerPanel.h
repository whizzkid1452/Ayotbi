#pragma once

#include "DesktopController.h"

namespace ayotbi::desktop {

bool createMarkerAtPlayhead(DesktopController&, const project::Id&, const std::string& name, bool snapToBar);
void goToAdjacentMarker(DesktopController&, bool forward);
[[nodiscard]] std::unique_ptr<juce::Component> createMarkerPanel(DesktopController&);

}
