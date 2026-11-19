#include "DesktopController.h"
#include "storage/JuceFilePath.h"
#include "storage/PluginPreset.h"

namespace ayotbi::desktop {
namespace {

using PresetResult = storage::StoreResult<project::Apply>;

PresetResult preparePreset(const juce::File& file, const project::Id& id, const project::Plugin& plugin,
    const storage::CapturedPluginState& current, storage::ProjectStore& store)
{
    auto loaded = storage::readPluginPreset(storage::filePath(file));
    if (auto* error = std::get_if<storage::StoreError>(&loaded)) return std::move(*error);

    const auto& preset = std::get<storage::CapturedPluginState>(loaded);
    if (preset.identifier != plugin.identifier || preset.format != plugin.format)
        return storage::StoreError { "preset_plugin_mismatch", "프리셋을 저장한 VST3와 선택한 장치가 다릅니다.", {} };

    const auto makePlugin = [&](const storage::CapturedPluginState& state) -> storage::StoreResult<project::Put<project::Plugin>> {
        auto hash = store.importPluginState(state.bytes);
        if (auto* error = std::get_if<storage::StoreError>(&hash)) return std::move(*error);

        auto value = plugin;
        value.stateHash = std::get<std::string>(std::move(hash));
        value.parameters = state.parameters;
        value.parameterOverrides.clear();
        return project::Put<project::Plugin> { id, std::move(value), project::PutMode::replace };
    };

    auto before = makePlugin(current);
    if (auto* error = std::get_if<storage::StoreError>(&before)) return std::move(*error);
    auto after = makePlugin(preset);
    if (auto* error = std::get_if<storage::StoreError>(&after)) return std::move(*error);

    return project::Apply { { std::get<project::Put<project::Plugin>>(std::move(after)) },
        { std::get<project::Put<project::Plugin>>(std::move(before)) } };
}

}

storage::StoreResult<storage::CapturedPluginState> DesktopController::capturePresetState(
    const project::Id& id, const project::ProjectSnapshot& expected)
{
    if (busy() || editingLocked() || inputActive() || playing() || automationRecording())
        return storage::StoreError { "preset_busy", "재생과 입력을 정지한 뒤 프리셋을 사용해주세요.", {} };
    if (!applyPluginParameterEdits())
        return storage::StoreError { "preset_parameter_edit", "플러그인 편집이 완료되면 프리셋을 다시 실행해주세요.", {} };

    const auto source = snapshot();
    const auto plugin = source.project->plugins.find(id);
    if (source.generation != expected.generation || source.revision != expected.revision || plugin == source.project->plugins.end()
        || plugin->second.format != project::PluginFormat::vst3)
        return storage::StoreError { "preset_plugin", "프로젝트 또는 장치가 바뀌었습니다. VST3를 다시 선택해주세요.", {} };

    juce::ScopedValueSetter<bool> preparing(preparingRuntime_, true);
    try {
        auto state = runtime().pluginSnapshots().capture(id);
        if (const auto* current = std::get_if<storage::CapturedPluginState>(&state);
            current && (current->format != plugin->second.format || current->identifier != plugin->second.identifier))
            return storage::StoreError { "preset_plugin", "실행 중인 플러그인의 식별자가 프로젝트와 다릅니다.", {} };

        return state;
    } catch (const std::exception& error) {
        return storage::StoreError { "preset_capture", error.what(), {} };
    }
}

void DesktopController::exportPluginPreset(const project::Id& id, const juce::File& file, const project::ProjectSnapshot& expected)
{
    auto captured = capturePresetState(id, expected);
    if (const auto* error = std::get_if<storage::StoreError>(&captured)) {
        changed(juce::String::fromUTF8(error->message.c_str()));
        return;
    }

    busy_ = true;
    changed(juce::String::fromUTF8("VST3 프리셋 저장 중…"));
    io_.addJob([target = std::weak_ptr(completion_), file, state = std::get<storage::CapturedPluginState>(std::move(captured))] {
        const auto result = storage::writePluginPreset(storage::filePath(file), state);
        post(target, [file, result](DesktopController& self) {
            self.busy_ = false;
            if (const auto* error = std::get_if<storage::StoreError>(&result)) {
                self.changed(juce::String::fromUTF8(error->message.c_str()));
                return;
            }

            self.changed(juce::String::fromUTF8("VST3 프리셋 저장 완료 · ") + file.getFileName());
        });
    });
}

void DesktopController::applyPluginPreset(const project::Id& id, const juce::File& file, const project::ProjectSnapshot& expected)
{
    auto captured = capturePresetState(id, expected);
    if (const auto* error = std::get_if<storage::StoreError>(&captured)) {
        changed(juce::String::fromUTF8(error->message.c_str()));
        return;
    }

    const auto source = snapshot();
    busy_ = true;
    changed(juce::String::fromUTF8("VST3 프리셋 확인 중…"));
    io_.addJob([target = std::weak_ptr(completion_), file, source, id, store = store_,
        state = std::get<storage::CapturedPluginState>(std::move(captured))] {
        auto prepared = preparePreset(file, id, source.project->plugins.at(id), state, *store);
        post(target, [source, prepared = std::move(prepared)](DesktopController& self) {
            self.busy_ = false;
            const auto current = self.snapshot();
            if (current.generation != source.generation || current.revision != source.revision || self.playing() || self.inputActive()) {
                self.changed(juce::String::fromUTF8("프리셋을 확인하는 동안 프로젝트가 바뀌었습니다. 다시 실행해주세요."));
                return;
            }
            if (const auto* error = std::get_if<storage::StoreError>(&prepared)) {
                self.changed(juce::String::fromUTF8(error->message.c_str()));
                return;
            }

            if (self.execute(std::get<project::Apply>(std::move(prepared))))
                self.changed(juce::String::fromUTF8("VST3 프리셋 적용 완료 · Undo 한 번으로 복원"));
        });
    });
}

}
