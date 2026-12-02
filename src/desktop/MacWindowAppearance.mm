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

bool isMacPopupMenuTransparencyEnabled()
{
    auto* preferences = [NSWorkspace sharedWorkspace];
    return !preferences.accessibilityDisplayShouldReduceTransparency
        && !preferences.accessibilityDisplayShouldIncreaseContrast;
}

void styleMacPopupMenuBackdrop(juce::Component& menu, float cornerRadius)
{
    auto* view = static_cast<NSView*>(menu.getWindowHandle());
    auto* window = view.window;
    if (window == nil || window.contentView != view) return;

    auto* container = [[[NSView alloc] initWithFrame:view.frame] autorelease];
    auto* backdrop = [[[NSVisualEffectView alloc] initWithFrame:container.bounds] autorelease];
    backdrop.material = NSVisualEffectMaterialMenu;
    backdrop.blendingMode = NSVisualEffectBlendingModeBehindWindow;
    backdrop.state = NSVisualEffectStateActive;
    backdrop.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    backdrop.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;

    const auto maskSize = cornerRadius * 2.0f + 1.0f;
    auto* mask = [NSImage imageWithSize:NSMakeSize(maskSize, maskSize) flipped:NO drawingHandler:^BOOL (NSRect bounds) {
        [[NSColor blackColor] setFill];
        [[NSBezierPath bezierPathWithRoundedRect:bounds xRadius:cornerRadius yRadius:cornerRadius] fill];
        return YES;
    }];
    mask.capInsets = NSEdgeInsetsMake(cornerRadius, cornerRadius, cornerRadius, cornerRadius);
    mask.resizingMode = NSImageResizingModeStretch;
    backdrop.maskImage = mask;

    // Keep JUCE's view on top so existing menu input and item rendering stay in its native peer.
    window.contentView = container;
    [container addSubview:backdrop];
    [container addSubview:view positioned:NSWindowAbove relativeTo:backdrop];
    view.frame = container.bounds;
    view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
}

}
