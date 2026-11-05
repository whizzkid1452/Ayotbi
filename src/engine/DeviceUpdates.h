#pragma once
#include <tracktion_engine/tracktion_engine.h>

namespace ayotbi::engine {
// Control thread only. The JUCE manager's pending change notification schedules
// Tracktion's wave-device rebuild, so consume it before flushing engine updates.
inline void flushDeviceUpdates(tracktion::engine::Engine& engine)
{
    auto& devices = engine.getDeviceManager();
    devices.deviceManager.dispatchPendingMessages();
    devices.dispatchPendingMidiUpdates();
    devices.dispatchPendingUpdates();
}
}
