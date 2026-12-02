#pragma once

namespace juce { class Component; }

namespace ayotbi::desktop {

void styleMacMainWindowTitleBar(juce::Component& mainWindow);
[[nodiscard]] bool isMacPopupMenuTransparencyEnabled();
void styleMacPopupMenuBackdrop(juce::Component& menu, float cornerRadius);

}
