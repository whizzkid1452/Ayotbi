#include "DesktopController.h"

namespace ayotbi::desktop {
bool DesktopController::setPluginBypassed(const project::Id& id, bool bypassed, const project::ProjectSnapshot& expected)
{
    const auto current = snapshot(); const auto found = current.project->plugins.find(id);
    if (current.generation != expected.generation || current.revision != expected.revision || found == current.project->plugins.end()) {
        changed(juce::String::fromUTF8("플러그인 또는 프로젝트가 바뀌었습니다. 다시 선택해주세요.")); return false;
    }
    auto plugin = found->second; plugin.bypassed = bypassed;
    return execute(project::Apply { { project::Put<project::Plugin> { id, std::move(plugin), project::PutMode::replace } } });
}
storage::StoreResult<PluginLatencyStatus> DesktopController::pluginLatencyStatus() const
{
    if (renderListening_) return storage::StoreError { "render_read_only", "렌더 청취에서는 원본 플러그인의 실시간 지연을 보고하지 않습니다.", {} };
    try {
        PluginLatencyStatus status; status.plugins = engine::readPluginLatencies(runtime().edit()); project::PluginLatencySamples samples;
        for (const auto& plugin : status.plugins) samples.emplace(plugin.id, plugin.samples);
        auto planned = project::planLatency(*snapshot().project, samples);
        if (const auto* errors = std::get_if<project::ValidationIssues>(&planned)) return storage::StoreError { errors->front().code, errors->front().message, {} };
        status.paths = std::get<project::LatencyPlan>(std::move(planned));
        if (auto* device = engine_->getDeviceManager().deviceManager.getCurrentAudioDevice()) {
            status.sampleRateHz = device->getCurrentSampleRate();
            const int input = device->getInputLatencyInSamples(), output = device->getOutputLatencyInSamples();
            if (!device->getActiveInputChannels().isZero() && input >= 0) status.inputSamples = input;
            if (!device->getActiveOutputChannels().isZero() && output >= 0) status.outputSamples = output;
        }
        return status;
    } catch (const std::exception& error) { return storage::StoreError { "plugin_latency_report", error.what(), {} }; }
}
std::vector<juce::PluginDescription> DesktopController::effects() const
{
    std::vector<juce::PluginDescription> result;
    for (const auto& description : engine_->getPluginManager().knownPluginList.getTypes()) if (!description.isInstrument) result.push_back(description);
    return result;
}
void DesktopController::connectEffect(const project::Id& trackId, const std::string& identity)
{
    if (busy() || inputActive()) return;
    const auto current = snapshot(); const auto track = current.project->tracks.find(trackId); const auto description = plugins_.find(identity);
    if (track == current.project->tracks.end() || description == plugins_.end() || description->second.isInstrument) {
        changed(juce::String::fromUTF8("트랙과 검사된 오디오 효과를 선택해주세요.")); return;
    }
    auto updated = track->second; const auto id = juce::Uuid().toString().toStdString(); updated.pluginChain.push_back(id);
    project::Plugin effect; effect.identifier = identity;
    if (execute(project::Apply { { project::Put<project::Plugin> { id, effect }, project::Put<project::Track> { trackId, std::move(updated), project::PutMode::replace } } }))
        changed(juce::String::fromUTF8("오디오 효과 연결 완료 · 우회와 지연 보고를 확인할 수 있습니다."));
}
}
