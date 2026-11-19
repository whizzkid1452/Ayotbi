#include "NativePluginEditor.h"
#include "DesktopController.h"
#include "WorkspaceColours.h"

namespace ayotbi::desktop {
namespace {
namespace te = tracktion::engine;

class NativePluginEditor final : public juce::DocumentWindow, private juce::AudioProcessorListener {
public:
    NativePluginEditor(DesktopController& controller, te::Plugin::WindowState& state,
        juce::AudioPluginInstance& instance, std::unique_ptr<te::Plugin::EditorComponent> editor)
        : DocumentWindow(state.plugin.getName(), workspaceColours::surface, closeButton, true),
          controller_(controller), state_(state), instance_(instance),
          pluginId_(state.plugin.state.getProperty("ayotbiId").toString().toStdString())
    {
        setUsingNativeTitleBar(true);
        setResizable(editor->allowWindowResizing(), false);
        setContentOwned(editor.release(), true);

        if (state.lastWindowBounds)
            setTopLeftPosition(state.lastWindowBounds->getPosition());
        else
            centreWithSize(getWidth(), getHeight());

        instance_.addListener(this);
    }

    ~NativePluginEditor() override
    {
        instance_.removeListener(this);
        state_.lastWindowBounds = getBounds();
    }

    void closeButtonPressed() override
    {
        juce::MessageManager::callAsync([window = juce::Component::SafePointer<NativePluginEditor>(this)] {
            if (!window) return;

            for (const auto& [index, gesture] : window->gestures_) window->finishGesture(index, gesture);
            window->state_.closeWindowExplicitly();
        });
    }

private:
    void audioProcessorParameterChanged(juce::AudioProcessor*, int index, float value) override
    {
        if (!juce::MessageManager::existsAndIsCurrentThread() || index < 0 || index >= instance_.getParameters().size()) return;

        auto* parameter = instance_.getHostedParameter(index);
        if (!parameter) return;

        const auto gesture = gestures_.find(index);
        controller_.queuePluginParameter(state_.edit, pluginId_, parameter->getParameterID().toStdString(), value,
            gesture == gestures_.end() ? std::nullopt : std::optional(gesture->second));
    }

    void audioProcessorParameterChangeGestureBegin(juce::AudioProcessor*, int index) override
    {
        if (juce::MessageManager::existsAndIsCurrentThread())
            gestures_.insert_or_assign(index, juce::Uuid().toString().toStdString());
    }

    void audioProcessorParameterChangeGestureEnd(juce::AudioProcessor*, int index) override
    {
        if (!juce::MessageManager::existsAndIsCurrentThread() || index < 0 || index >= instance_.getParameters().size()) return;

        const auto gesture = gestures_.find(index);
        if (gesture == gestures_.end()) return;

        finishGesture(index, gesture->second);
        gestures_.erase(gesture);
    }

    void finishGesture(int index, const project::Id& gesture)
    {
        if (const auto* parameter = instance_.getHostedParameter(index))
            controller_.endAutomationGesture({ project::AutomationTarget::pluginParameter, pluginId_, parameter->getParameterID().toStdString() }, gesture);
    }

    void audioProcessorChanged(juce::AudioProcessor*, const ChangeDetails&) override {}

    DesktopController& controller_;
    te::Plugin::WindowState& state_;
    juce::AudioPluginInstance& instance_;
    project::Id pluginId_;
    std::map<int, project::Id> gestures_;
};

}

std::unique_ptr<juce::Component> createNativePluginEditor(DesktopController& controller, te::PluginWindowState& state)
{
    auto* pluginState = dynamic_cast<te::Plugin::WindowState*>(&state);
    if (!pluginState) return {};

    auto* external = dynamic_cast<te::ExternalPlugin*>(&pluginState->plugin);
    if (!external || !external->isVST3()) return {};

    auto* instance = external->getAudioPluginInstance();
    if (!instance || !instance->hasEditor()) return {};

    auto editor = external->createEditor();
    if (!editor) return {};

    return std::make_unique<NativePluginEditor>(controller, *pluginState, *instance, std::move(editor));
}

}
