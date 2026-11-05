#pragma once
#include "PianoRoll.h"
namespace ayotbi::desktop {
[[nodiscard]] std::unique_ptr<juce::DialogWindow> createPianoRollWindow(DesktopController&, project::Id clipId = {});
}
