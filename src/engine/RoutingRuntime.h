#pragma once
#include "project/RoutingEdit.h"
#include <tracktion_engine/tracktion_engine.h>

namespace ayotbi::engine {
struct RouteControl {
    tracktion::engine::VolumeAndPanPlugin* output = nullptr;
    tracktion::engine::AuxSendPlugin* send = nullptr;
    float gainDb = 0;
};
[[nodiscard]] tracktion::engine::VolumeAndPanPlugin* mixerFader(tracktion::engine::AudioTrack&);
[[nodiscard]] bool hasSidechainInput(const tracktion::engine::ExternalPlugin&);
void configureSidechain(tracktion::engine::ExternalPlugin&, const tracktion::engine::AudioTrack&);
struct InstrumentOutputBus {
    int index;
    juce::String name;
};

[[nodiscard]] std::vector<InstrumentOutputBus> instrumentOutputBuses(tracktion::engine::ExternalPlugin&);
void configureRouting(tracktion::engine::Edit&, const project::Project&);
[[nodiscard]] std::vector<RouteControl> prepareRouteControls(tracktion::engine::Edit&, const project::Project&, const project::RoutingAudibility&);
void applyRouteControls(const std::vector<RouteControl>&) noexcept;
}
