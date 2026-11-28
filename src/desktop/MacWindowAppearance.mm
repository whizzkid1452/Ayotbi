#include "MacWindowAppearance.h"
#include "WorkspaceColours.h"

#import <AppKit/AppKit.h>

namespace ayotbi::desktop {

void styleMacMainWindowTitleBar(juce::Component& mainWindow)
{
    auto* view = static_cast<NSView*>(mainWindow.getWindowHandle());
    auto* window = view.window;
    const auto surface = workspaceColours::surface;

    // Let the window background show through the native title bar while JUCE lays out its content below it.
    window.backgroundColor = [NSColor colorWithSRGBRed:surface.getFloatRed()
                                                green:surface.getFloatGreen()
                                                 blue:surface.getFloatBlue()
                                                alpha:surface.getFloatAlpha()];
    window.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    window.titlebarAppearsTransparent = YES;
    window.titlebarSeparatorStyle = NSTitlebarSeparatorStyleNone;
}

}
