#include "TracktionPluginStateSource.h"

#include <cmath>
#include <stdexcept>

namespace ayotbi::engine {
namespace {
namespace te = tracktion::engine;

void requireMessageThread()
{
    if (!juce::MessageManager::getInstance()->isThisTheMessageThread())
        throw std::runtime_error("Plugin snapshot capture requires the JUCE message thread");
}

bool transportStopped(te::Edit& edit)
{
    const auto& transport = edit.getTransport();
    return !transport.isPlaying() && !transport.isRecording()
        && !transport.isStopping() && !transport.isRecordingStopping();
}
}

TracktionPluginStateSource::TracktionPluginStateSource(te::Edit& edit, bool captureAllowed, std::set<project::Id> preservedPlugins)
    : edit_(edit), captureAllowed_(captureAllowed), preservedPlugins_(std::move(preservedPlugins)) {}

storage::SnapshotRuntime TracktionPluginStateSource::runtime() const
{
    requireMessageThread();
    const auto revision = static_cast<juce::int64>(edit_.state.getProperty("ayotbiRevision", -1));
    if (revision < 0) throw std::runtime_error("Execution state has no valid model revision");
    return { { edit_.state.getProperty("ayotbiProjectId").toString().toStdString(),
        edit_.state.getProperty("ayotbiGeneration").toString().toStdString(),
        static_cast<project::Revision>(revision) }, transportStopped(edit_) };
}

storage::PluginSavePolicy TracktionPluginStateSource::savePolicy(const project::Id& id) const
{
    if (captureAllowed_ && preservedPlugins_.contains(id)) return storage::PluginSavePolicy::preserveModelState;
    return storage::PluginSavePolicy::stoppedOnly;
}

storage::StoreResult<storage::CapturedPluginState> TracktionPluginStateSource::capture(const project::Id& id)
{
    requireMessageThread();
    if (!captureAllowed_) return storage::StoreError { "render_read_only", "렌더 청취에서는 원본 플러그인 상태를 캡처할 수 없습니다.", {} };
    if (!transportStopped(edit_))
        return storage::StoreError { "transport_not_stopped", "Stop transport before collecting plugin state", {} };

    te::ExternalPlugin* external = nullptr;
    for (auto* track : te::getAudioTracks(edit_)) {
        for (auto* plugin : track->pluginList.getPlugins()) {
            if (plugin->state.getProperty("ayotbiId").toString().toStdString() != id) continue;
            auto* candidate = dynamic_cast<te::ExternalPlugin*>(plugin);
            if (!candidate || external)
                return storage::StoreError { "ambiguous_runtime_plugin", "Runtime plugin ID is invalid or duplicated: " + id, {} };
            external = candidate;
        }
    }
    if (!external || !external->getAudioPluginInstance() || external->getLoadError().isNotEmpty())
        return storage::StoreError { "missing_runtime_plugin", "Runtime plugin is unavailable: " + id, {} };

    const auto format = external->desc.pluginFormatName;
    if (format != "VST3" && format != "AudioUnit")
        return storage::StoreError { "unsupported_plugin_format", "Only VST3 and AudioUnit snapshots are supported", {} };
    auto* processor = external->getAudioPluginInstance();
    juce::MemoryBlock state;
    processor->getStateInformation(state);
    if (state.getSize() > 64 * 1024 * 1024)
        return storage::StoreError { "plugin_state_too_large", "Plugin state exceeds 64 MiB", {} };

    storage::CapturedPluginState result;
    result.format = format == "VST3" ? project::PluginFormat::vst3 : project::PluginFormat::audioUnit;
    result.identifier = external->state.getProperty("ayotbiPluginIdentifier").toString().toStdString();
    if (result.identifier.empty()) return storage::StoreError { "invalid_runtime_plugin_identity", "Runtime plugin has no model identity", {} };
    if (state.getSize() != 0) {
        const auto* bytes = static_cast<const char*>(state.getData());
        result.bytes.assign(bytes, bytes + state.getSize());
    }
    for (int i = 0; i < processor->getParameters().size(); ++i) {
        auto* parameter = processor->getHostedParameter(i);
        const auto parameterId = parameter->getParameterID().toStdString();
        const auto value = parameter->getValue();
        if (parameterId.empty() || !std::isfinite(value) || value < 0 || value > 1
            || !result.parameters.emplace(parameterId, value).second)
            return storage::StoreError { "invalid_plugin_parameter", "Plugin returned an invalid or duplicate parameter ID", {} };
    }
    return result;
}
}
