#include "DesktopController.h"

namespace ayotbi::desktop {
namespace {
project::Id newId() { return juce::Uuid().toString().toStdString(); }
}
storage::StoreResult<std::optional<project::Put<project::Plugin>>> DesktopController::automationRegistration(
    const project::AutomationAddress& address, const project::Project& source)
{
    using Registration = std::optional<project::Put<project::Plugin>>;
    if (address.target != project::AutomationTarget::pluginParameter) return Registration {};

    const auto found = source.plugins.find(address.targetId);
    if (found != source.plugins.end() && found->second.parameters.contains(address.parameterId)) return Registration {};

    const auto value = pluginParameterValue(address.targetId, address.parameterId);
    if (found == source.plugins.end() || !value)
        return storage::StoreError { "missing_parameter", "오토메이션 대상 파라미터를 찾을 수 없습니다.", {} };

    auto plugin = found->second;
    plugin.parameters.emplace(address.parameterId, *value);
    return Registration { project::Put<project::Plugin> { address.targetId, std::move(plugin), project::PutMode::replace } };
}

bool DesktopController::editAutomation(const project::AutomationEdit& edit, const project::ProjectSnapshot& expected)
{
    const auto current = snapshot();
    if (current.generation != expected.generation || current.revision != expected.revision) {
        changed(juce::String::fromUTF8("프로젝트가 바뀌었습니다. 오토메이션을 다시 선택해주세요.")); return false;
    }
    std::optional<project::Put<project::Plugin>> registration;
    if (const auto* create = std::get_if<project::CreateAutomationLane>(&edit)) {
        auto planned = automationRegistration(create->address, *current.project);
        if (const auto* error = std::get_if<storage::StoreError>(&planned)) {
            changed(juce::String::fromUTF8(error->message.c_str()));
            return false;
        }
        registration = std::get<decltype(registration)>(std::move(planned));
    }

    auto candidate = current.project;
    if (registration) {
        auto registered = *candidate;
        registered.plugins.at(registration->id) = registration->value;
        candidate = std::make_shared<const project::Project>(std::move(registered));
    }
    auto plan = project::planAutomationEdit(*candidate, edit);
    if (const auto* errors = std::get_if<project::ValidationIssues>(&plan)) {
        changed(errors->empty() ? juce::String::fromUTF8("오토메이션 편집 실패") : juce::String::fromUTF8(errors->front().message.c_str())); return false;
    }
    auto changes = std::get<project::Apply>(std::move(plan));
    if (registration) changes.commands.insert(changes.commands.begin(), std::move(*registration));
    return execute(std::move(changes));
}

bool DesktopController::armAutomationRecording(const project::AutomationAddress& address, AutomationRecordMode mode, double initialValue)
{
    if (mode == AutomationRecordMode::read) {
        if (automationRecording()) return false;

        automationArm_.reset();
        changed(juce::String::fromUTF8("Read · 기존 오토메이션을 재생합니다."));
        return true;
    }
    if (busy() || editingLocked() || inputActive() || !playing()) {
        changed(juce::String::fromUTF8("재생 중에 기록 모드와 대상을 준비해주세요."));
        return false;
    }

    if (const auto loop = playbackLoop(); loop && loop->enabled) {
        changed(juce::String::fromUTF8("연속된 범위에 기록하려면 루프 재생을 꺼주세요."));
        return false;
    }
    auto registration = automationRegistration(address, *snapshot().project);
    if (const auto* error = std::get_if<storage::StoreError>(&registration)) {
        changed(juce::String::fromUTF8(error->message.c_str()));
        return false;
    }
    if (auto& parameter = std::get<std::optional<project::Put<project::Plugin>>>(registration); parameter
        && !execute(project::Apply { { std::move(*parameter) } })) return false;

    automationArm_ = AutomationArm { snapshot().generation, address, mode };
    if (mode == AutomationRecordMode::write) {
        if (startAutomationRecording(address, initialValue)) return true;

        automationArm_.reset();
        return false;
    }
    changed(juce::String::fromUTF8(mode == AutomationRecordMode::touch
        ? "Touch 준비 · 제스처를 놓으면 해당 구간을 적용합니다."
        : "Latch 준비 · 첫 조절값부터 기록하고 정지까지 마지막 값을 유지합니다."));
    return true;
}

bool DesktopController::recordAutomationControl(const project::AutomationAddress& address, double value, const project::Id& gesture)
{
    if (!automationArm_ || automationArm_->generation != snapshot().generation || automationArm_->address != address || gesture.empty())
        return false;

    if (!automationTake_) {
        if (!playing() || !startAutomationRecording(address, value)) return false;

        automationTake_->gesture = gesture;
        return true;
    }
    if (automationArm_->mode == AutomationRecordMode::touch && automationTake_->gesture != gesture) return false;

    return recordAutomationValue(value);
}

void DesktopController::endAutomationGesture(const project::AutomationAddress& address, const project::Id& gesture)
{
    if (!automationArm_ || automationArm_->mode != AutomationRecordMode::touch || automationArm_->address != address
        || !automationTake_ || automationTake_->gesture != gesture) return;

    const auto generation = automationArm_->generation;
    post(completion_, [address, gesture, generation](DesktopController& self) {
        if (!self.automationArm_ || self.automationArm_->generation != generation || self.automationArm_->address != address
            || !self.automationTake_ || self.automationTake_->gesture != gesture) return;

        self.finishAutomationRecording(true);
    });
}

bool DesktopController::startAutomationRecording(const project::AutomationAddress& address, double initialValue)
{
    if (editingLocked() || busy() || inputActive() || !playing()) { changed(juce::String::fromUTF8("입력·다른 작업을 정지하고 재생한 뒤 오토메이션 기록을 시작해주세요.")); return false; }
    if (!applyPluginParameterEdits()) return false;

    const auto source = snapshot(); const auto position = project::ticksAtSeconds(*source.project, positionSeconds());
    if (!position) { changed(juce::String::fromUTF8("기록 시작 위치를 표현할 수 없습니다.")); return false; }
    auto recording = std::make_unique<AutomationRecordingState>(); recording->source = source;
    project::Id laneId = newId();
    for (const auto& [id, lane] : source.project->automation) if (project::automationAddress(lane) == address) laneId = id;
    recording->take = { laneId, address, *position, *position, {} };
    const auto errors = project::recordAutomationSample(recording->take, { newId(), newId(), *position, initialValue });
    if (!errors.empty()) { changed(juce::String::fromUTF8(errors.front().message.c_str())); return false; }
    const auto planned = project::planAutomationTake(*source.project, recording->take);
    if (const auto* rejected = std::get_if<project::ValidationIssues>(&planned)) {
        changed(juce::String::fromUTF8(rejected->front().message.c_str())); return false;
    }
    try {
        juce::ScopedValueSetter<bool> suppressNotifications(flushingPluginParameters_, true);
        recording->write = std::make_unique<engine::AutomationWrite>(runtime().edit(), address);
        recording->write->setValue(initialValue);
    } catch (const std::exception& error) {
        changed(juce::String::fromUTF8(error.what()));
        return false;
    }

    recording->lastValue = initialValue;
    automationTake_ = std::move(recording);
    changed(juce::String::fromUTF8("오토메이션 기록 중"));
    return true;
}
bool DesktopController::recordAutomationValue(double value)
{
    if (!automationWriting()) return false;
    const auto position = project::ticksAtSeconds(*automationTake_->source.project, positionSeconds());
    if (!position) { changed(juce::String::fromUTF8("기록 위치를 표현할 수 없습니다. 기록을 완료해주세요.")); return false; }
    const auto errors = project::recordAutomationSample(automationTake_->take, { newId(), newId(), *position, value });
    if (!errors.empty()) { changed(juce::String::fromUTF8(errors.front().message.c_str())); return false; }
    juce::ScopedValueSetter<bool> suppressNotifications(flushingPluginParameters_, true);
    automationTake_->write->setValue(value);
    automationTake_->lastValue = value;
    return true;
}
bool DesktopController::finishAutomationRecording(bool continuePlaying)
{
    if (!automationTake_) {
        if (!automationArm_) return false;

        cancelAutomationRecording();
        return true;
    }
    if (automationWriting() && !recordAutomationValue(automationTake_->lastValue)) return false;

    auto take = std::move(automationTake_);
    {
        juce::ScopedValueSetter<bool> suppressNotifications(flushingPluginParameters_, true);
        take->write.reset();
    }
    if (!continuePlaying) runtime().stop();
    const auto current = snapshot();
    if (current.generation != take->source.generation || current.revision != take->source.revision) {
        automationTake_ = std::move(take); changed(juce::String::fromUTF8("기록 시작 후 프로젝트가 바뀌었습니다. 기록을 보존하고 적용을 중단했습니다.")); return false;
    }
    auto planned = project::planAutomationTake(*current.project, take->take, newId);
    if (const auto* errors = std::get_if<project::ValidationIssues>(&planned)) {
        automationTake_ = std::move(take); changed(juce::String::fromUTF8(errors->front().message.c_str())); return false;
    }
    if (!execute(std::get<project::Apply>(std::move(planned)))) { automationTake_ = std::move(take); return false; }
    if (!continuePlaying) automationArm_.reset();
    changed(juce::String::fromUTF8(continuePlaying ? "Touch 구간 적용 · 다음 제스처를 기다립니다."
                                                    : "오토메이션 기록 적용 완료 · 실행 취소 한 번으로 복원합니다."));
    return true;
}
void DesktopController::cancelAutomationRecording()
{
    if (!automationTake_ && !automationArm_) return;

    automationArm_.reset();
    {
        juce::ScopedValueSetter<bool> suppressNotifications(flushingPluginParameters_, true);
        automationTake_.reset();
    }
    changed(juce::String::fromUTF8("오토메이션 기록 취소 · 기존 레인은 유지했습니다."));
}
}
