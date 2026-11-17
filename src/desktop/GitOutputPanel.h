#pragma once

#include "DesktopController.h"

namespace ayotbi::desktop {

// A read-only log of Git, LFS and remote operations with their results, like VS Code's Git output channel.
[[nodiscard]] std::unique_ptr<juce::Component> createGitOutputPanel(DesktopController&);

}
