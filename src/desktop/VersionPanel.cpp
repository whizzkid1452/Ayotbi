#include "VersionPanel.h"
#include "BranchPanel.h"
#include "CollaborationPanel.h"
#include "RemoteSyncPanel.h"
#include "VersionReviewPanel.h"
#include "WorkspaceColours.h"

namespace ayotbi::desktop {
namespace {
juce::String tr(const char* text) { return juce::String::fromUTF8(text); }
class VersionPanel final : public juce::Component, private juce::Timer {
public:
    explicit VersionPanel(DesktopController& controller) : controller_(controller)
    {
        setSize(840, 620);
        for (auto* label : { &title_, &notice_, &identity_, &status_ }) { addAndMakeVisible(label); label->setColour(juce::Label::textColourId, workspaceColours::text); }
        title_.setText(tr("저장한 시점을 버전으로 기록하기"), juce::dontSendNotification);
        notice_.setText(tr("프로젝트 저장 → 저장소 초기화 → 작성자·메시지 입력 → 버전 기록\n음원·플러그인 상태는 LFS로 보관하며 자동 저장·녹음 원본·파형 캐시는 제외합니다."), juce::dontSendNotification);
        for (auto* field : { &name_, &email_, &message_, &history_ }) addAndMakeVisible(field);
        name_.setTitle(tr("버전 작성자 이름")); email_.setTitle(tr("버전 작성자 이메일")); message_.setTitle(tr("버전 기록 메시지")); history_.setTitle(tr("프로젝트 버전 이력"));
        name_.setTextToShowWhenEmpty(tr("작성자 이름"), workspaceColours::disabled); email_.setTextToShowWhenEmpty(tr("이메일"), workspaceColours::disabled);
        message_.setTextToShowWhenEmpty(tr("이번 버전에서 기록할 내용"), workspaceColours::disabled); message_.setMultiLine(true);
        history_.setMultiLine(true); history_.setReadOnly(true); history_.setScrollbarsShown(true);
        for (auto* button : { &save_, &initialise_, &commit_, &refresh_, &branches_, &review_, &collaboration_, &sync_ }) addAndMakeVisible(button);
        branches_.onClick = [this] { branchWindow_ = createBranchWindow(controller_); };
        review_.onClick = [this] { reviewWindow_ = createVersionReviewWindow(controller_, { name_.getText().toStdString(), email_.getText().toStdString() }); };
        collaboration_.onClick = [this] {
            if (!collaborationWindow_) collaborationWindow_ = createCollaborationWindow();
            else collaborationWindow_->setVisible(true);
            collaborationWindow_->toFront(true);
        };
        sync_.onClick = [this] {
            if (!syncWindow_) syncWindow_ = createRemoteSyncWindow(controller_);
            else syncWindow_->setVisible(true);
            syncWindow_->toFront(true);
        };
        save_.onClick = [this] { controller_.requestSave(); };
        initialise_.onClick = [this] { controller_.initialiseVersions(); };
        commit_.onClick = [this] { controller_.saveAndCommitVersion({ name_.getText().toStdString(), email_.getText().toStdString() }, message_.getText().toStdString()); };
        refresh_.onClick = [this] { controller_.refreshVersions(); };
        startTimerHz(5); controller_.refreshVersions(); timerCallback();
    }
    void paint(juce::Graphics& graphics) override { graphics.fillAll(workspaceColours::surface); }
    void resized() override
    {
        title_.setBounds(20, 14, 800, 32); notice_.setBounds(20, 52, 800, 56);
        save_.setBounds(24, 122, 150, 32); initialise_.setBounds(188, 122, 190, 32); refresh_.setBounds(392, 122, 130, 32);
        branches_.setBounds(536, 122, 136, 32); review_.setBounds(686, 122, 128, 32);
        identity_.setBounds(20, 166, 800, 50); name_.setBounds(24, 224, 250, 30); email_.setBounds(288, 224, 350, 30);
        message_.setBounds(24, 268, 610, 64); commit_.setBounds(650, 280, 160, 36);
        history_.setBounds(24, 348, 790, 166); status_.setBounds(20, 528, 464, 80);
        collaboration_.setBounds(490, 546, 154, 32);
        sync_.setBounds(654, 546, 156, 32);
    }
private:
    void timerCallback() override
    {
        const bool available = !controller_.busy() && !controller_.editingLocked() && !controller_.inputActive();
        const auto& repository = controller_.versionRepository(); const bool initialised = repository && repository->initialised;
        save_.setEnabled(available); initialise_.setEnabled(available && !initialised); refresh_.setEnabled(available);
        commit_.setEnabled(available && initialised);
        commit_.setButtonText(controller_.dirty() ? tr("저장 후 버전 기록") : tr("저장 버전 기록"));
        branches_.setEnabled(available && initialised && repository->head);
        review_.setEnabled(available && initialised && repository->head);
        auto info = repository ? juce::String(repository->gitVersion + " · " + repository->lfsVersion) : tr("Git·LFS 도구 확인 전");
        if (initialised) info += "\n" + juce::String(repository->branch) + " · " + (repository->head ? juce::String(repository->head->substr(0, 12)) : tr("첫 커밋 전"));
        identity_.setText(info, juce::dontSendNotification);
        juce::String entries;
        for (const auto& entry : controller_.versionHistory()) entries += juce::String(entry.commit.substr(0, 12)) + "  "
            + juce::String::fromUTF8(entry.author.name.c_str()) + "\n" + juce::String::fromUTF8(entry.message.c_str()) + "\n\n";
        if (entries != shownHistory_) { shownHistory_ = entries; history_.setText(entries, false); }
        status_.setText(controller_.status() + (controller_.status() == controller_.versionStatus() ? juce::String() : "\n" + controller_.versionStatus()), juce::dontSendNotification);
    }
    DesktopController& controller_;
    juce::Label title_, notice_, identity_, status_;
    juce::TextEditor name_, email_, message_, history_;
    juce::TextButton save_ { tr("프로젝트 저장") }, initialise_ { tr("버전 저장소 초기화") }, commit_ { tr("저장 버전 기록") }, refresh_ { tr("이력 새로고침") };
    juce::String shownHistory_;
    juce::TextButton branches_ { tr("브랜치·작업 공간") };
    juce::TextButton review_ { tr("비교·병합") };
    std::unique_ptr<juce::DialogWindow> branchWindow_;
    std::unique_ptr<juce::DialogWindow> reviewWindow_, collaborationWindow_, syncWindow_;
    juce::TextButton collaboration_ { tr("협업 계정") }, sync_ { tr("원격 동기화") };
};
class VersionWindow final : public juce::DialogWindow {
public:
    explicit VersionWindow(DesktopController& controller) : DialogWindow(tr("프로젝트 버전·이력"), workspaceColours::surface, true)
    { setUsingNativeTitleBar(true); setContentOwned(new VersionPanel(controller), true); centreWithSize(840, 620); setVisible(true); }
    void closeButtonPressed() override { setVisible(false); }
};
}
std::unique_ptr<juce::Component> createVersionPanel(DesktopController& controller)
{
    return std::make_unique<VersionPanel>(controller);
}

std::unique_ptr<juce::DialogWindow> createVersionWindow(DesktopController& controller) { return std::make_unique<VersionWindow>(controller); }
}
