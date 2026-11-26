#include "MacUpdateChecks.h"

#import <Sparkle/Sparkle.h>

namespace ayotbi::desktop {

std::function<bool()> startMacUpdateChecks()
{
    auto* controller = [[SPUStandardUpdaterController alloc] initWithStartingUpdater:NO
        updaterDelegate:nil userDriverDelegate:nil];
    [controller startUpdater];

    if (controller.updater.automaticallyChecksForUpdates)
        [controller.updater checkForUpdatesInBackground];

    return [controller] {
        if (!controller.updater.canCheckForUpdates) return false;

        [controller checkForUpdates:nil];
        return true;
    };
}

}
