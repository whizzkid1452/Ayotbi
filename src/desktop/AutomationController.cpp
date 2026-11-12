#include "DesktopController.h"

namespace ayotbi::desktop {
namespace {
project::Id newId() { return juce::Uuid().toString().toStdString(); }
}
bool DesktopController::editAutomation(const project::AutomationEdit& edit, const project::ProjectSnapshot& expected)
{
    const auto current = snapshot();
    if (current.generation != expected.generation || current.revision != expected.revision) {
        changed(juce::String::fromUTF8("프로젝트가 바뀌었습니다. 오토메이션을 다시 선택해주세요.")); return false;
    }
    auto plan = project::planAutomationEdit(*current.project, edit);
    if (const auto* errors = std::get_if<project::ValidationIssues>(&plan)) {
        changed(errors->empty() ? juce::String::fromUTF8("오토메이션 편집 실패") : juce::String::fromUTF8(errors->front().message.c_str())); return false;
    }
    return execute(std::get<project::Apply>(std::move(plan)));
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
    try { recording->write = std::make_unique<engine::AutomationWrite>(runtime().edit(), address); recording->write->setValue(initialValue); }
    catch (const std::exception& error) { changed(juce::String::fromUTF8(error.what())); return false; }
    recording->lastValue = initialValue; automationTake_ = std::move(recording);
    changed(juce::String::fromUTF8("오토메이션 기록 중 · 기록 슬라이더를 조절한 뒤 완료를 누르세요.")); return true;
}
bool DesktopController::recordAutomationValue(double value)
{
    if (!automationWriting()) return false;
    const auto position = project::ticksAtSeconds(*automationTake_->source.project, positionSeconds());
    if (!position) { changed(juce::String::fromUTF8("기록 위치를 표현할 수 없습니다. 기록을 완료해주세요.")); return false; }
    const auto errors = project::recordAutomationSample(automationTake_->take, { newId(), newId(), *position, value });
    if (!errors.empty()) { changed(juce::String::fromUTF8(errors.front().message.c_str())); return false; }
    automationTake_->write->setValue(value); automationTake_->lastValue = value; return true;
}
bool DesktopController::finishAutomationRecording()
{
    if (!automationTake_) return false;
    if (automationWriting() && !recordAutomationValue(automationTake_->lastValue)) return false;
    auto take = std::move(automationTake_); take->write.reset(); runtime().stop();
    const auto current = snapshot();
    if (current.generation != take->source.generation || current.revision != take->source.revision) {
        automationTake_ = std::move(take); changed(juce::String::fromUTF8("기록 시작 후 프로젝트가 바뀌었습니다. 기록을 보존하고 적용을 중단했습니다.")); return false;
    }
    auto planned = project::planAutomationTake(*current.project, take->take);
    if (const auto* errors = std::get_if<project::ValidationIssues>(&planned)) {
        automationTake_ = std::move(take); changed(juce::String::fromUTF8(errors->front().message.c_str())); return false;
    }
    if (!execute(std::get<project::Apply>(std::move(planned)))) { automationTake_ = std::move(take); return false; }
    changed(juce::String::fromUTF8("오토메이션 기록 적용 완료 · 실행 취소 한 번으로 복원합니다.")); return true;
}
void DesktopController::cancelAutomationRecording()
{
    if (!automationTake_) return;
    automationTake_.reset(); changed(juce::String::fromUTF8("오토메이션 기록 취소 · 기존 레인은 유지했습니다."));
}
}
