#pragma once
#include "project/LatencyPlan.h"
#include <tracktion_engine/tracktion_engine.h>
#include <atomic>

namespace ayotbi::engine {
struct PluginLatency {
    project::Id id, trackId;
    juce::String name;
    int samples = 0;
    bool bypassed = false;
    double sampleRateHz = 0;
};
[[nodiscard]] std::vector<PluginLatency> readPluginLatencies(tracktion::engine::Edit&);
[[nodiscard]] project::PluginLatencySamples pluginLatencyFingerprint(tracktion::engine::Edit&);
class InputLatencyGuard final : private juce::AudioProcessorListener {
public:
    ~InputLatencyGuard() override { reset(); }
    void arm(tracktion::engine::Edit&);
    [[nodiscard]] bool poll(tracktion::engine::Edit&);
    [[nodiscard]] bool changed() const { return changed_.load(); }
    void invalidate() { changed_.store(true); }
    void reset();
private:
    std::optional<project::PluginLatencySamples> baseline_;
    std::vector<juce::AudioProcessor*> processors_;
    std::atomic_bool changed_ { false };
    void audioProcessorParameterChanged(juce::AudioProcessor*, int, float) override {}
    void audioProcessorChanged(juce::AudioProcessor*, const juce::AudioProcessorListener::ChangeDetails&) override;
};
}
