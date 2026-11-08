#include "PluginLatency.h"
#include <stdexcept>
#include <set>

namespace ayotbi::engine {
std::vector<PluginLatency> readPluginLatencies(tracktion::engine::Edit& edit)
{
    std::vector<PluginLatency> result; std::set<project::Id> ids;
    for (auto* track : tracktion::engine::getAudioTracks(edit)) for (auto* plugin : track->pluginList) {
        auto* external = dynamic_cast<tracktion::engine::ExternalPlugin*>(plugin); if (!external) continue;
        const auto id = external->state.getProperty("ayotbiId").toString().toStdString(); auto* processor = external->getAudioPluginInstance();
        if (!project::isObjectId(id) || !ids.insert(id).second || !processor || processor->getLatencySamples() < 0) throw std::runtime_error("Invalid runtime plugin latency report");
        const double rate = edit.getTransport().getCurrentPlaybackContext() ? processor->getSampleRate() : 0;
        result.push_back({ id, track->state.getProperty("ayotbiId").toString().toStdString(), external->getName(), processor->getLatencySamples(), !external->isEnabled(), rate });
    }
    return result;
}
project::PluginLatencySamples pluginLatencyFingerprint(tracktion::engine::Edit& edit)
{
    project::PluginLatencySamples result;
    for (const auto& latency : readPluginLatencies(edit)) result.emplace(latency.id, latency.samples);
    return result;
}
void InputLatencyGuard::arm(tracktion::engine::Edit& edit)
{
    reset();
    for (auto* track : tracktion::engine::getAudioTracks(edit)) for (auto* plugin : track->pluginList)
        if (auto* external = dynamic_cast<tracktion::engine::ExternalPlugin*>(plugin)) {
            auto* processor = external->getAudioPluginInstance(); if (!processor) throw std::runtime_error("Input latency target is unavailable");
            processors_.push_back(processor); processor->addListener(this);
        }
    baseline_ = pluginLatencyFingerprint(edit);
}
void InputLatencyGuard::audioProcessorChanged(juce::AudioProcessor*, const juce::AudioProcessorListener::ChangeDetails& details)
{
    if (details.latencyChanged) changed_.store(true);
}
bool InputLatencyGuard::poll(tracktion::engine::Edit& edit)
{
    if (!baseline_ || changed_.load()) return changed_.load();
    try { if (pluginLatencyFingerprint(edit) != *baseline_) changed_.store(true); }
    catch (const std::exception&) { changed_.store(true); }
    return changed_.load();
}
void InputLatencyGuard::reset()
{
    for (auto* processor : processors_) processor->removeListener(this);
    processors_.clear(); baseline_.reset(); changed_.store(false);
}
}
