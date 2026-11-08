#include "RecoveryPanel.h"
#include <algorithm>

namespace ayotbi::desktop {
namespace {
juce::String text(const char* value) { return juce::String::fromUTF8(value); }
juce::String kindLabel(storage::RecoveryKind kind)
{
    if (kind == storage::RecoveryKind::pluginSnapshot) return text("편집 + 플러그인 전체 상태");
    if (kind == storage::RecoveryKind::automationTake) return text("미완료 오토메이션 · 플러그인 미수집");
    if (kind == storage::RecoveryKind::midiTake) return text("진행 중 MIDI · 미완료 원본 포함 · 플러그인 미수집");
    return text("편집 초안 · 플러그인 미수집");
}
class RecoveryPanel final : public juce::Component, private juce::ListBoxModel, private juce::Timer {
public:
    explicit RecoveryPanel(DesktopController& controller) : controller_(controller)
    {
        setSize(1000, 650); addAndMakeVisible(list_); list_.setModel(this); list_.setRowHeight(64);
        for (auto* button : { &save_, &refresh_, &restore_, &cache_, &projectSave_, &play_, &exportMidi_ }) addAndMakeVisible(button);
        for (auto* label : { &status_, &detail_, &projectStatus_ }) { addAndMakeVisible(label); label->setColour(juce::Label::textColourId, juce::Colour(0xffc8d7e6)); }
        detail_.setJustificationType(juce::Justification::topLeft);
        save_.onClick = [this] { controller_.saveRecovery(); };
        refresh_.onClick = [this] { controller_.refreshRecoveries(); };
        restore_.onClick = [this] { if (selected_ > 0) controller_.restoreRecovery(selected_); };
        cache_.onClick = [this] { controller_.collectLocalCache(); };
        projectSave_.onClick = [this] { controller_.save(); }; play_.onClick = [this] { controller_.playPause(); };
        exportMidi_.onClick = [this] {
            if (selected_ <= 0) return;
            chooser_ = std::make_unique<juce::FileChooser>(text("미완료 MIDI 원본 내보내기"), juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("recovered-incomplete.mid"), "*.mid");
            chooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
                [safe = juce::Component::SafePointer<RecoveryPanel>(this), sequence = selected_](const juce::FileChooser& chooser) {
                    if (safe && chooser.getResult() != juce::File {}) safe->controller_.exportRecoveryMidi(sequence, chooser.getResult());
                });
        };
        controller_.refreshRecoveries(); timerCallback(); startTimerHz(4);
    }
    ~RecoveryPanel() override { stopTimer(); list_.setModel(nullptr); }
    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(0xff17212b)); g.setColour(juce::Colour(0xffdeebf6)); g.setFont(juce::FontOptions(22.0f));
        g.drawText(text("자동 저장 · 복구"), 24, 14, 430, 36, juce::Justification::centredLeft);
        g.setFont(juce::FontOptions(12.0f)); g.setColour(juce::Colour(0xff9fb6c9));
        g.drawText(text("10초 주기 · 재생·입력 중에는 편집 초안 보존 · 정지 상태에서 플러그인 전체 상태 수집"), 24, 62, 952, 24, juce::Justification::centredLeft);
        g.drawText(text("복구는 기존 파일을 유지한 채 후보를 엽니다. 현재 편집을 먼저 저장하고 선택한 항목을 확인하세요."), 24, 94, 952, 24, juce::Justification::centredLeft);
        g.drawText(text("최근 16개와 마지막 전체 상태 보존 · 중단된 WAV는 입력·녹음 창에서 복구 · 원본 자산·녹음은 캐시 정리 대상 제외"), 24, 582, 952, 24, juce::Justification::centredLeft);
    }
    void resized() override
    {
        play_.setBounds(330, 20, 144, 30); save_.setBounds(488, 20, 152, 30); refresh_.setBounds(654, 20, 152, 30); restore_.setBounds(820, 20, 156, 30);
        list_.setBounds(24, 132, 952, 330); detail_.setBounds(20, 480, 956, 64); projectStatus_.setBounds(20, 548, 788, 24); exportMidi_.setBounds(820, 544, 156, 30);
        projectSave_.setBounds(24, 616, 156, 30); status_.setBounds(192, 618, 614, 24); cache_.setBounds(820, 616, 156, 30);
    }
private:
    int getNumRows() override { return static_cast<int>(controller_.recoveries().records.size()); }
    void paintListBoxItem(int index, juce::Graphics& g, int width, int height, bool selected) override
    {
        const auto& records = controller_.recoveries().records; if (index < 0 || index >= static_cast<int>(records.size())) return;
        const auto& record = records[static_cast<std::size_t>(index)];
        g.fillAll(juce::Colour(selected ? 0xff2c5364 : 0xff222e3a)); g.setColour(juce::Colour(0xffd9e6f0)); g.setFont(juce::FontOptions(14.0f));
        const auto stamp = juce::Time(record.createdMs).formatted("%Y-%m-%d %H:%M:%S");
        g.drawText(stamp + text(" · ") + juce::String(record.source.project->name), 12, 4, width - 24, 26, juce::Justification::centredLeft);
        g.setColour(juce::Colour(0xffaac3d4)); g.setFont(juce::FontOptions(12.0f));
        g.drawText(kindLabel(record.kind) + text(" · 편집 ") + juce::String(record.source.revision) + (record.contentIssue ? text(" · 연결 파일 누락") : juce::String {}), 12, 32, width - 24, height - 34, juce::Justification::centredLeft);
    }
    void selectedRowsChanged(int row) override
    {
        const auto& records = controller_.recoveries().records;
        selected_ = row >= 0 && row < static_cast<int>(records.size()) ? records[static_cast<std::size_t>(row)].sequence : 0;
        refreshDetails();
    }
    void refreshDetails()
    {
        const auto& records = controller_.recoveries().records;
        const auto found = std::find_if(records.begin(), records.end(), [&](const auto& record) { return record.sequence == selected_; });
        if (found == records.end()) { detail_.setText(text("복구할 항목을 선택하세요."), juce::dontSendNotification); return; }
        auto message = kindLabel(found->kind) + "\n";
        if (found->baseDocumentHash && controller_.savedDocumentHash() && found->baseDocumentHash != controller_.savedDocumentHash())
            message = kindLabel(found->kind) + text(" · 열어둔 저장본과 기준 다름\n");
        message += found->kind == storage::RecoveryKind::pluginSnapshot ? text("수집 시점의 편집과 플러그인 상태를 함께 엽니다.")
            : text("실시간 플러그인 전체 상태를 수집하지 않은 초안입니다. 모델에 저장된 마지막 플러그인 상태로 열립니다.");
        message += found->midi ? text("\n복구는 노트를 자동 등록하지 않습니다. MIDI 원본 내보내기로 미완료 파일을 확인하세요.")
            : found->automation ? text("\n미완료 기록을 반영한 뒤 Undo 한 번으로 원래 레인을 복원할 수 있습니다.")
            : text("\n복구 후에는 새 편집 세대로 시작합니다. 원래 프로젝트 파일은 저장 버튼을 누르기 전까지 유지합니다.");
        if (found->contentIssue) message = text("연결 파일이 없어 프로젝트 복구를 막았습니다. 보존된 MIDI 원본은 내보낼 수 있습니다.\n") + juce::String::fromUTF8(found->contentIssue->message.c_str());
        detail_.setText(message, juce::dontSendNotification);
    }
    void timerCallback() override
    {
        std::vector<std::int64_t> rows; for (const auto& record : controller_.recoveries().records) rows.push_back(record.sequence);
        if (rows != rows_) {
            rows_ = std::move(rows); list_.updateContent();
            const auto found = std::find(rows_.begin(), rows_.end(), selected_);
            if (found != rows_.end()) list_.selectRow(static_cast<int>(found - rows_.begin()));
            else if (!rows_.empty()) list_.selectRow(0);
            else selected_ = 0;
        }
        const bool available = !controller_.busy() && !controller_.recoveryWriting();
        save_.setEnabled(!controller_.recoveryWriting() && (available || controller_.automationRecording())); refresh_.setEnabled(available);
        restore_.setEnabled(selected_ > 0 && controller_.canRestoreRecovery()); cache_.setEnabled(available && !controller_.inputActive() && !controller_.playing());
        projectSave_.setEnabled(available && !controller_.inputActive()); play_.setEnabled(available && !controller_.inputActive()); play_.setButtonText(controller_.playing() ? text("정지") : text("재생"));
        projectStatus_.setText(controller_.status(), juce::dontSendNotification);
        const auto& records = controller_.recoveries().records;
        const auto selected = std::find_if(records.begin(), records.end(), [&](const auto& record) { return record.sequence == selected_; });
        if (selected != records.end() && selected->contentIssue) restore_.setEnabled(false);
        exportMidi_.setEnabled(available && !controller_.inputActive() && std::any_of(records.begin(), records.end(), [&](const auto& record) { return record.sequence == selected_ && record.midi.has_value(); }));
        status_.setText(controller_.recoveryStatus(), juce::dontSendNotification); refreshDetails();
    }
    DesktopController& controller_; juce::ListBox list_;
    juce::Label status_, detail_, projectStatus_; std::int64_t selected_ = 0; std::vector<std::int64_t> rows_;
    juce::TextButton save_ { text("지금 복구 자료 저장") }, refresh_ { text("목록 새로고침") }, restore_ { text("선택한 항목 복구") }, cache_ { text("임시 캐시 정리") };
    juce::TextButton projectSave_ { text("프로젝트 저장") }, play_ { text("재생") };
    juce::TextButton exportMidi_ { text("MIDI 원본 내보내기") }; std::unique_ptr<juce::FileChooser> chooser_;
};
class RecoveryWindow final : public juce::DialogWindow {
public:
    explicit RecoveryWindow(DesktopController& controller) : DialogWindow(text("자동 저장·복구"), juce::Colour(0xff17212b), true)
    { setUsingNativeTitleBar(true); setContentOwned(new RecoveryPanel(controller), true); centreWithSize(getWidth(), getHeight()); setVisible(true); }
    void closeButtonPressed() override { setVisible(false); }
};
}
std::unique_ptr<juce::DialogWindow> createRecoveryWindow(DesktopController& controller) { return std::make_unique<RecoveryWindow>(controller); }
}
