#pragma once

#include <tracktion_engine/tracktion_engine.h>

namespace ayotbi::desktop {

class DesktopController;

[[nodiscard]] std::unique_ptr<juce::Component> createNativePluginEditor(
    DesktopController&, tracktion::engine::PluginWindowState&);

}
