#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace ayotbi::desktop {

[[nodiscard]] std::unique_ptr<juce::DialogWindow> createCollaborationWindow();

}
