#include "DesktopController.h"
#include "engine/PluginParameter.h"

#include <algorithm>
#include <cmath>

namespace ayotbi::desktop {
namespace {
namespace te = tracktion::engine;

te::ExternalPlugin* findNativePlugin(te::Edit& edit, const project::Id& id)
{
    for (auto* plugin : te::getAllPlugins(edit, false)) {
        if (plugin->state.getProperty("ayotbiId").toString().toStdString() == id)
            return dynamic_cast<te::ExternalPlugin*>(plugin);
    }

    return nullptr;
}

}

bool DesktopController::isInstrumentPlugin(const project::Plugin& plugin) const
{
    const auto known = plugins_.find(plugin.identifier);
    return known != plugins_.end() && known->second.isInstrument;
}

bool DesktopController::hasTrackInstrument(const project::Id& trackId, const project::ProjectSnapshot& source) const
{
    const auto track = source.project->tracks.find(trackId);
    if (track == source.project->tracks.end()) return false;

    if (!track->second.drumPads.empty()) return true;

    const auto& chain = track->second.pluginChain;
    return std::any_of(chain.begin(), chain.end(), [&](const auto& id) {
        return isInstrumentPlugin(source.project->plugins.at(id));
    });
}

bool DesktopController::canMovePlugin(const project::Id& trackId, const project::Id& id, project::PluginChainDirection direction,
    const project::ProjectSnapshot& source) const
{
    const auto track = source.project->tracks.find(trackId);
    const auto plugin = source.project->plugins.find(id);
    if (track == source.project->tracks.end() || plugin == source.project->plugins.end() || isInstrumentPlugin(plugin->second)) return false;

    const auto adjacent = project::adjacentPlugin(track->second, id, direction);
    return adjacent && !isInstrumentPlugin(source.project->plugins.at(*adjacent));
}

std::vector<juce::PluginDescription> DesktopController::pluginReplacements(const project::Id& id, const project::ProjectSnapshot& source) const
{
    const auto plugin = source.project->plugins.find(id);
    if (plugin == source.project->plugins.end()) return {};

    auto candidates = isInstrumentPlugin(plugin->second) ? instruments() : effects();
    std::erase_if(candidates, [&](const auto& description) {
        return plugins::pluginIdentity(description) == plugin->second.identifier;
    });
    return candidates;
}

bool DesktopController::applyPluginChainEdit(const project::Id& trackId, const project::Id& id, const project::PluginChainEdit& edit,
    const project::ProjectSnapshot& expected)
{
    if (editingLocked() || busy() || inputActive()) return false;

    const auto current = snapshot();
    if (current.generation != expected.generation || current.revision != expected.revision) {
        changed(juce::String::fromUTF8("플러그인 목록이 바뀌었습니다. 다시 선택해주세요."));
        return false;
    }
    if (!applyPluginParameterEdits()) return false;

    auto plan = project::planPluginChainEdit(*snapshot().project, trackId, id, edit);
    if (const auto* errors = std::get_if<project::ValidationIssues>(&plan)) {
        changed(juce::String::fromUTF8(errors->front().message.c_str()));
        return false;
    }

    return execute(std::get<project::Apply>(std::move(plan)));
}

bool DesktopController::movePlugin(const project::Id& trackId, const project::Id& id, project::PluginChainDirection direction,
    const project::ProjectSnapshot& expected)
{
    if (!canMovePlugin(trackId, id, direction, expected)) return false;

    return applyPluginChainEdit(trackId, id, project::MovePluginInChain { direction }, expected);
}

bool DesktopController::removePlugin(const project::Id& trackId, const project::Id& id, const project::ProjectSnapshot& expected)
{
    return applyPluginChainEdit(trackId, id, project::RemovePluginFromChain {}, expected);
}

bool DesktopController::replacePlugin(const project::Id& trackId, const project::Id& id, const std::string& identity,
    const project::ProjectSnapshot& expected)
{
    const auto source = expected.project->plugins.find(id);
    const auto replacement = plugins_.find(identity);
    if (source == expected.project->plugins.end() || replacement == plugins_.end() || source->second.identifier == identity
        || isInstrumentPlugin(source->second) != replacement->second.isInstrument) return false;

    project::Plugin plugin;
    plugin.identifier = identity;
    return applyPluginChainEdit(trackId, id, project::ReplacePluginInChain {
        juce::Uuid().toString().toStdString(), std::move(plugin) }, expected);
}

std::vector<engine::InstrumentOutputBus> DesktopController::instrumentOutputs(const project::Id& id) const
{
    auto* plugin = findNativePlugin(runtime().edit(), id);
    if (!plugin) return {};

    return engine::instrumentOutputBuses(*plugin);
}

bool DesktopController::setInstrumentOutput(const project::Id& pluginId, int busIndex,
    std::optional<project::Id> destination, const project::ProjectSnapshot& expected)
{
    if (editingLocked() || busy() || inputActive() || playing()) return false;

    const auto current = snapshot();
    if (current.generation != expected.generation || current.revision != expected.revision
        || !current.project->plugins.contains(pluginId)) {
        changed(juce::String::fromUTF8("프로젝트나 악기가 변경되었습니다. 다시 선택해주세요."));
        return false;
    }

    const auto& project = *current.project;
    const auto owner = std::ranges::find_if(project.tracks, [&](const auto& entry) {
        const auto& chain = entry.second.pluginChain;
        return !chain.empty() && chain.front() == pluginId;
    });
    if (owner == project.tracks.end()) return false;

    const project::InstrumentOutput address { pluginId, busIndex };
    const auto connection = std::ranges::find_if(project.routes, [&](const auto& entry) {
        return entry.second.instrumentOutput == address;
    });
    if (!destination)
        return connection == project.routes.end() || editRouting(project::RemoveSend { connection->first }, current);

    const auto outputs = instrumentOutputs(pluginId);
    if (std::ranges::none_of(outputs, [busIndex](const auto& port) { return port.index == busIndex; })) {
        changed(juce::String::fromUTF8("이 VST3의 보조 출력이 비활성 상태입니다."));
        return false;
    }

    if (connection != project.routes.end()) {
        auto route = connection->second;
        if (route.destinationTrackId == destination) return true;

        route.destinationTrackId = std::move(destination);
        return editRouting(project::SetRoute { connection->first, std::move(route) }, current);
    }

    const auto routeId = juce::Uuid().toString().toStdString();
    return editRouting(project::SetRoute { routeId,
        { owner->first, std::move(destination), project::RouteKind::instrumentOutput, 0, false, address }, project::PutMode::create }, current);
}

bool DesktopController::hasPluginSidechainInput(const project::Id& id) const
{
    const auto* plugin = findNativePlugin(runtime().edit(), id);
    return plugin && engine::hasSidechainInput(*plugin);
}

bool DesktopController::setPluginSidechain(const project::Id& id, std::optional<project::Id> key,
    const project::ProjectSnapshot& expected)
{
    if (editingLocked() || busy() || inputActive() || playing()) return false;

    const auto current = snapshot();
    if (current.generation != expected.generation || current.revision != expected.revision
        || !current.project->plugins.contains(id) || (key && !hasPluginSidechainInput(id))) {
        changed(juce::String::fromUTF8("사이드체인 입력 또는 프로젝트가 변경되었습니다. 다시 선택해주세요."));
        return false;
    }
    if (!applyPluginParameterEdits()) return false;

    auto plugin = snapshot().project->plugins.at(id);
    if (plugin.sidechainSource == key) return true;

    plugin.sidechainSource = std::move(key);
    return execute(project::Apply { { project::Put<project::Plugin> { id, std::move(plugin), project::PutMode::replace } } });
}

std::vector<std::pair<std::string, juce::String>> DesktopController::pluginParameters(const project::Id& id) const
{
    std::vector<std::pair<std::string, juce::String>> parameters;
    auto* native = findNativePlugin(runtime().edit(), id);
    auto* instance = native ? native->getAudioPluginInstance() : nullptr;
    if (!instance) return parameters;

    for (int index = 0; index < instance->getParameters().size(); ++index) {
        if (auto* parameter = instance->getHostedParameter(index))
            parameters.emplace_back(parameter->getParameterID().toStdString(), parameter->getName(100));
    }

    return parameters;
}

std::optional<float> DesktopController::pluginParameterValue(const project::Id& id, const std::string& key) const
{
    auto* native = findNativePlugin(runtime().edit(), id);
    auto* instance = native ? native->getAudioPluginInstance() : nullptr;
    if (!instance) return {};

    if (const auto* parameter = engine::findPluginParameter(*instance, key)) return parameter->getValue();

    return {};
}

void DesktopController::setPluginParameter(const project::Id& id, const std::string& key, float value,
    const project::ProjectSnapshot& expected)
{
    const auto current = snapshot();
    if (editingLocked() || busy() || inputActive() || current.generation != expected.generation
        || current.revision != expected.revision || !pluginParameterValue(id, key)) {
        changed(juce::String::fromUTF8("프로젝트나 플러그인이 변경되었습니다. 파라미터를 다시 선택해주세요."));
        return;
    }

    if (!std::isfinite(value) || value < 0 || value > 1) {
        changed(juce::String::fromUTF8("파라미터는 0부터 1 사이의 값을 입력해주세요."));
        return;
    }

    queuePluginParameter(runtime().edit(), id, key, value, {});
}

bool DesktopController::openPluginEditor(const project::Id& id, const project::ProjectSnapshot& expected)
{
    if (editingLocked() || inputActive() || (busy() && !canEditAutomationPlugin(id))) return false;

    const auto current = snapshot();
    if (expected.generation != current.generation || !current.project->plugins.contains(id)) {
        changed(juce::String::fromUTF8("플러그인 또는 프로젝트가 바뀌었습니다. 다시 선택해주세요."));
        return false;
    }

    auto* plugin = findNativePlugin(runtime().edit(), id);
    if (plugin && static_cast<bool>(plugin->state.getProperty("ayotbiFrozenPlugin"))) {
        changed(juce::String::fromUTF8("장치를 편집하려면 트랙 고정을 해제해주세요."));
        return false;
    }
    if (plugin && plugin->windowState) {
        plugin->showWindowExplicitly();
        if (plugin->windowState->isWindowShowing()) {
            plugin->windowState->pluginWindow->toFront(true);
            return true;
        }
    }

    changed(juce::String::fromUTF8("이 VST3의 네이티브 편집기를 열 수 없습니다."));
    return false;
}

std::vector<DesktopController::OpenPluginEditor> DesktopController::openPluginEditors() const
{
    std::vector<OpenPluginEditor> editors;
    for (auto* plugin : te::getAllPlugins(runtime().edit(), false)) {
        if (!plugin->windowState || !plugin->windowState->isWindowShowing()) continue;

        const auto id = plugin->state.getProperty("ayotbiId").toString().toStdString();
        if (!id.empty()) editors.push_back({ id, plugin->windowState->pluginWindow->getBounds() });
    }

    return editors;
}

void DesktopController::restorePluginEditors(const std::vector<OpenPluginEditor>& editors)
{
    for (const auto& editor : editors) {
        auto* plugin = findNativePlugin(runtime().edit(), editor.pluginId);
        if (!plugin || !plugin->windowState || static_cast<bool>(plugin->state.getProperty("ayotbiFrozenPlugin"))) continue;

        plugin->windowState->lastWindowBounds = editor.bounds;
        plugin->showWindowExplicitly();
    }
}

bool DesktopController::canEditAutomationPlugin(const project::Id& id) const
{
    return automationWriting() && automationArm_ && !busy_ && !inputActive() && !editingLocked()
        && automationArm_->address.target == project::AutomationTarget::pluginParameter && automationArm_->address.targetId == id;
}

void DesktopController::refreshPluginEditorAvailability()
{
    if (!session_) return;

    const bool available = !busy() && !editingLocked() && !inputActive();
    for (auto* window : te::PluginWindowState::getAllWindows(runtime().edit())) {
        if (!window->pluginWindow) continue;

        const auto* state = dynamic_cast<const te::Plugin::WindowState*>(window);
        const auto pluginId = state ? state->plugin.state.getProperty("ayotbiId").toString().toStdString() : project::Id {};
        window->pluginWindow->setEnabled(available || canEditAutomationPlugin(pluginId));
    }
    if (available) schedulePluginParameterEdits();
}

void DesktopController::schedulePluginParameterEdits()
{
    if (flushingPluginParameters_ || pluginParameterUpdateScheduled_ || pluginParameterEdits_.empty()) return;

    pluginParameterUpdateScheduled_ = true;
    post(completion_, [](DesktopController& self) {
        self.pluginParameterUpdateScheduled_ = false;
        self.applyPluginParameterEdits();
    });
}

void DesktopController::queuePluginParameter(const te::Edit& edit, const project::Id& id,
    std::string parameterId, float value, std::optional<project::Id> undoGroup)
{
    if (preparingRuntime_ || flushingPluginParameters_ || &runtime().edit() != &edit
        || parameterId.empty() || !std::isfinite(value) || value < 0 || value > 1) return;

    const auto source = snapshot();
    if (!source.project->plugins.contains(id)) return;

    const project::AutomationAddress address { project::AutomationTarget::pluginParameter, id, parameterId };
    if (automationArm_ && automationArm_->generation == source.generation && automationArm_->address == address && playing()) {
        if (undoGroup) {
            recordAutomationControl(address, value, *undoGroup);
            return;
        }
        if (automationWriting()) return;
    }

    if (!pluginParameterEdits_.empty()) {
        auto& previous = pluginParameterEdits_.back();
        if (previous.generation == source.generation && previous.pluginId == id && previous.parameterId == parameterId
            && previous.undoGroup == undoGroup) {
            previous.value = value;
            return;
        }
    }

    pluginParameterEdits_.push_back({ source.generation, id, std::move(parameterId), value, std::move(undoGroup) });
    schedulePluginParameterEdits();
}

bool DesktopController::applyPluginParameterEdits()
{
    if (flushingPluginParameters_ || pluginParameterEdits_.empty()) return true;
    if (editingLocked() || preparingRuntime_ || checkpointPending_ || automationRecording() || inputActive()) return false;

    const juce::ScopedValueSetter<bool> flushing(flushingPluginParameters_, true);
    while (!pluginParameterEdits_.empty()) {
        const auto pending = pluginParameterEdits_.front();
        const auto source = snapshot();
        const auto found = source.project->plugins.find(pending.pluginId);
        if (source.generation == pending.generation && found != source.project->plugins.end()) {
            auto plugin = found->second;
            const auto& settings = plugin.parameterSettings();
            const auto previous = settings.find(pending.parameterId);
            if (previous == settings.end() || !juce::approximatelyEqual(static_cast<float>(previous->second), pending.value)) {
                if (plugin.stateHash) plugin.parameterOverrides[pending.parameterId] = pending.value;
                plugin.parameters[pending.parameterId] = pending.value;
                if (!execute(project::Apply { { project::Put<project::Plugin> {
                    pending.pluginId, std::move(plugin), project::PutMode::replace } } }, pending.undoGroup)) return false;
            }
        }

        pluginParameterEdits_.pop_front();
    }

    if (onChange) onChange();
    return true;
}

bool DesktopController::setPluginBypassed(const project::Id& id, bool bypassed, const project::ProjectSnapshot& expected)
{
    const auto current = snapshot(); const auto found = current.project->plugins.find(id);
    if (current.generation != expected.generation || current.revision != expected.revision || found == current.project->plugins.end()) {
        changed(juce::String::fromUTF8("플러그인 또는 프로젝트가 바뀌었습니다. 다시 선택해주세요.")); return false;
    }
    if (!applyPluginParameterEdits()) return false;

    auto plugin = snapshot().project->plugins.at(id);
    plugin.bypassed = bypassed;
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
