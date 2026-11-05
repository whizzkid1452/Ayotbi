#include "AutomationRuntime.h"
#include "RoutingRuntime.h"
#include "project/AudioClipEdit.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace ayotbi::engine {
namespace te = tracktion::engine;
namespace {
float parameterValue(project::AutomationTarget target, double value)
{
    if (!project::validAutomationValue(target, value)) throw std::runtime_error("Automation value is outside the supported target range");
    return target == project::AutomationTarget::trackGain ? te::decibelsToVolumeFaderPosition(static_cast<float>(value)) : static_cast<float>(value);
}
}
te::AutomatableParameter::Ptr automationParameter(te::Edit& edit, const project::AutomationAddress& address)
{
    for (auto* track : te::getAudioTracks(edit)) {
        if (address.target != project::AutomationTarget::pluginParameter) {
            if (track->state.getProperty("ayotbiId").toString().toStdString() != address.targetId) continue;
            auto* volume = mixerFader(*track); if (!volume) throw std::runtime_error("Automation track fader is missing");
            return address.target == project::AutomationTarget::trackGain ? volume->volParam : volume->panParam;
        }
        for (auto* plugin : track->pluginList) {
            if (plugin->state.getProperty("ayotbiId").toString().toStdString() != address.targetId) continue;
            auto* external = dynamic_cast<te::ExternalPlugin*>(plugin);
            if (!external || !external->getAudioPluginInstance()) throw std::runtime_error("Automation plugin is unavailable");
            auto* processor = external->getAudioPluginInstance();
            // Tracktion's curve IDs can be parameter indices for VST3 wrappers.
            // Resolve the persisted JUCE ID first, then use that runtime index.
            for (int index = 0; index < processor->getParameters().size(); ++index) {
                if (processor->getHostedParameter(index)->getParameterID().toStdString() != address.parameterId) continue;
                const auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(processor->getParameters()[index]);
                const auto nativeId = withId ? withId->paramID : juce::String(index);
                te::AutomatableParameter::Ptr matched;
                for (auto* parameter : external->getAutomatableParameters()) {
                    if (parameter == external->dryGain.get() || parameter == external->wetGain.get() || parameter->paramID != nativeId) continue;
                    if (matched) throw std::runtime_error("Runtime plugin automation ID is ambiguous");
                    matched = parameter;
                }
                if (matched) return matched;
                throw std::runtime_error("Plugin parameter cannot be automated");
            }
            throw std::runtime_error("Stable plugin automation parameter ID is unavailable");
        }
    }
    throw std::runtime_error("Automation target is unavailable");
}
void configureAutomation(te::Edit& edit, const project::Project& project)
{
    edit.getAutomationRecordManager().setWritingAutomation(false); edit.getAutomationRecordManager().setReadingAutomation(true);
    for (const auto& [id, lane] : project.automation) {
        auto parameter = automationParameter(edit, project::automationAddress(lane)); auto& curve = parameter->getCurve();
        curve.clear(); std::vector<std::pair<project::Id, project::AutomationPoint>> points(lane.points.begin(), lane.points.end());
        std::sort(points.begin(), points.end(), [](const auto& a, const auto& b) { return a.second.position < b.second.position; });
        double previous = -1;
        for (const auto& [pointId, point] : points) {
            const auto time = project::secondsAtTicks(project, point.position);
            if (!std::isfinite(time) || time > 86400 || time <= previous) throw std::runtime_error("Automation point time is unsupported or loses precision");
            previous = time;
            const int index = curve.addPoint(tracktion::TimePosition::fromSeconds(time), parameterValue(lane.target, point.value), 0);
            curve.state.getChild(index).setProperty("ayotbiId", juce::String(pointId), nullptr);
        }
        curve.state.setProperty("ayotbiLaneId", juce::String(id), nullptr); parameter->updateStream();
    }
}
AutomationWrite::AutomationWrite(te::Edit& edit, project::AutomationAddress address)
    : address_(std::move(address)), parameter_(automationParameter(edit, address_)),
      previous_(parameter_->getCurrentExplicitValue()), bypass_(parameter_->getCurve().bypass.get())
{
    parameter_->getCurve().bypass = true;
}
AutomationWrite::~AutomationWrite()
{
    parameter_->setParameter(previous_, juce::sendNotification); parameter_->getCurve().bypass = bypass_;
    parameter_->updateFromAutomationSources(parameter_->getEdit().getTransport().getPosition());
}
void AutomationWrite::setValue(double value) { parameter_->setParameter(parameterValue(address_.target, value), juce::sendNotification); }
}
