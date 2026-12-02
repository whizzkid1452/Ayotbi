#include "BranchPanel.h"
#include "WorkspaceColours.h"

namespace ayotbi::desktop {
namespace {
juce::String tr(const char* text) { return juce::String::fromUTF8(text); }
class BranchPanel final : public juce::Component, private juce::Timer {
public:
    explicit BranchPanel(DesktopController& controller) : controller_(controller)
    {
        setSize(840, 600);
        for (auto* label : { &title_, &notice_, &current_, &status_ }) { addAndMakeVisible(label); label->setColour(juce::Label::textColourId, workspaceColours::text); }
        title_.setText(tr("브랜치별 작업 공간"), juce::dontSendNotification);
        notice_.setText(tr("새 브랜치는 현재 Git 커밋에서 시작합니다. 현재의 미커밋 편집을 새 분기에 넣으려면 먼저 버전으로 기록하세요.\n다른 브랜치를 열면 현재 편집·플러그인 상태를 이전 공간에 저장하며 Git 커밋하지 않습니다.\n대상 문서·미디어·실행 후보 검사 뒤 전환합니다. 다시 열 때 Undo는 새로 시작합니다."), juce::dontSendNotification);
        for (auto* field : { &name_, &list_ }) addAndMakeVisible(field);
        name_.setTitle(tr("만들거나 열 브랜치 이름")); name_.setTextToShowWhenEmpty(tr("예: variation-b"), workspaceColours::disabled);
        list_.setTitle(tr("브랜치와 작업 공간 목록")); list_.setMultiLine(true); list_.setReadOnly(true); list_.setScrollbarsShown(true);
        for (auto* button : { &create_, &open_, &refresh_, &save_ }) addAndMakeVisible(button);
        create_.onClick = [this] { controller_.createBranch(name_.getText().trim().toStdString()); };
        open_.onClick = [this] { controller_.switchBranch(name_.getText().trim().toStdString()); };
        refresh_.onClick = [this] { controller_.refreshBranches(); }; save_.onClick = [this] { controller_.requestSave(); };
        startTimerHz(5); controller_.refreshBranches(); timerCallback();
    }
    void paint(juce::Graphics& graphics) override { graphics.fillAll(workspaceColours::surface); }
    void resized() override
    {
        title_.setBounds(20, 14, 800, 32); notice_.setBounds(20, 54, 800, 84); current_.setBounds(20, 148, 800, 56);
        name_.setBounds(24, 218, 410, 32); create_.setBounds(448, 218, 170, 32); open_.setBounds(632, 218, 180, 32);
        list_.setBounds(24, 268, 788, 190); save_.setBounds(24, 474, 150, 32); refresh_.setBounds(188, 474, 150, 32);
        status_.setBounds(20, 520, 800, 70);
    }
private:
    void timerCallback() override
    {
        const bool available = !controller_.busy() && !controller_.editingLocked() && !controller_.inputActive() && !controller_.playing() && !controller_.hasPendingMidiBackup();
        const auto& repository = controller_.versionRepository();
        create_.setEnabled(available && repository && repository->head); open_.setEnabled(available && repository && repository->head);
        save_.setEnabled(available); refresh_.setEnabled(available);
        juce::String current = repository && repository->initialised ? tr("현재 브랜치: ") + juce::String::fromUTF8(repository->branch.c_str()) : tr("버전 저장소 확인 전");
        if (controller_.dirty()) current += tr(" · 저장 전 편집 있음");
        else if (repository && repository->savedSourceHash && repository->savedSourceHash != repository->committedSourceHash) current += tr(" · 저장한 미커밋 작업 있음");
        else if (repository && repository->head) current += tr(" · 저장본 기록됨");
        current += "\n" + controller_.folder().getFullPathName(); current_.setText(current, juce::dontSendNotification);
        juce::String entries;
        for (const auto& branch : controller_.branchList()) entries += juce::String::fromUTF8(branch.name.c_str()) + "  " + juce::String(branch.head.substr(0, 12))
            + (branch.workspace ? branch.managedWorkspace ? tr(" · 작업 공간 보존됨") : tr(" · 외부 또는 준비 중 공간") : tr(" · 처음 열 때 공간 준비")) + "\n";
        if (entries != shownList_) { shownList_ = entries; list_.setText(entries, false); }
        const auto text = controller_.status() + (controller_.status() == controller_.branchStatus() ? juce::String() : "\n" + controller_.branchStatus());
        status_.setText(text, juce::dontSendNotification);
    }
    DesktopController& controller_;
    juce::Label title_, notice_, current_, status_;
    juce::TextEditor name_, list_;
    juce::TextButton create_ { tr("브랜치 만들기") }, open_ { tr("브랜치 열기") }, refresh_ { tr("목록 새로고침") }, save_ { tr("프로젝트 저장") };
    juce::String shownList_;
};
class BranchWindow final : public juce::DialogWindow {
public:
    explicit BranchWindow(DesktopController& controller) : DialogWindow(tr("브랜치·작업 공간"), workspaceColours::surface, true)
    { setUsingNativeTitleBar(true); setContentOwned(new BranchPanel(controller), true); centreWithSize(840, 600); setVisible(true); }
    void closeButtonPressed() override { setVisible(false); }
};
}
std::unique_ptr<juce::Component> createBranchPanel(DesktopController& controller)
{
    return std::make_unique<BranchPanel>(controller);
}

std::unique_ptr<juce::DialogWindow> createBranchWindow(DesktopController& controller) { return std::make_unique<BranchWindow>(controller); }
}
