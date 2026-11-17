#include "RemoteSyncPanel.h"
#include "WorkspaceColours.h"

namespace ayotbi::desktop {
namespace {

juce::String tr(const char* text) { return juce::String::fromUTF8(text); }

class RemoteSyncPanel final : public juce::Component, private juce::Timer {
public:
    explicit RemoteSyncPanel(DesktopController& controller) : controller_(controller)
    {
        setSize(720, 390);
        addAndMakeVisible(originLabel_);
        addAndMakeVisible(projectLabel_);
        addAndMakeVisible(branchLabel_);
        addAndMakeVisible(origin_);
        addAndMakeVisible(project_);
        addAndMakeVisible(provider_);
        provider_.setTitle(tr("원격 서비스"));
        provider_.addItemList({ "Ayotbi", "GitHub" }, 1);
        provider_.setSelectedId(1, juce::dontSendNotification);
        provider_.onChange = [this] {
            project_.clear();
            refreshProvider();
        };
        addAndMakeVisible(branch_);
        addAndMakeVisible(notice_);
        addAndMakeVisible(status_);
        for (auto* button : { &load_, &save_, &push_, &fetch_, &pull_, &cancel_, &open_ })
            addAndMakeVisible(button);

        origin_.setTitle(tr("협업 서버 주소"));
        origin_.setTextToShowWhenEmpty("https://collaboration.example", workspaceColours::disabled);
        origin_.setText(juce::SystemStats::getEnvironmentVariable("AYOTBI_COLLABORATION_ORIGIN", {}), false);
        project_.setTitle(tr("서버 프로젝트 식별자"));
        project_.setInputRestrictions(140);
        branch_.setTitle(tr("원격 브랜치"));
        branch_.setText("main", false);
        branch_.setInputRestrictions(160);
        refreshProvider();

        load_.onClick = [this] { controller_.loadRemoteConnection(); };
        save_.onClick = [this] { controller_.startRemoteTransfer(RemoteOperation::save, link()); };
        push_.onClick = [this] { controller_.startRemoteTransfer(RemoteOperation::push, link()); };
        fetch_.onClick = [this] { controller_.startRemoteTransfer(RemoteOperation::fetch, link()); };
        pull_.onClick = [this] { chooseDestination(); };
        cancel_.onClick = [this] { controller_.cancelRemoteTransfer(); };
        open_.onClick = [this] { controller_.openPulledProject(); };

        revision_ = controller_.remoteLinkRevision();
        formFolder_ = controller_.folder();
        if (controller_.versionRepository() && controller_.versionRepository()->initialised)
            controller_.loadRemoteConnection();

        startTimerHz(5);
        timerCallback();
    }

    void paint(juce::Graphics& g) override { g.fillAll(workspaceColours::surface); }

    void resized() override
    {
        auto area = getLocalBounds().reduced(20);
        auto heading = area.removeFromTop(52);
        provider_.setBounds(heading.removeFromLeft(120).withHeight(30));
        notice_.setBounds(heading.withTrimmedLeft(10));
        for (const auto& [label, field] : { std::pair { &originLabel_, &origin_ }, std::pair { &projectLabel_, &project_ },
            std::pair { &branchLabel_, &branch_ } }) {
            auto row = area.removeFromTop(32);
            label->setBounds(row.removeFromLeft(132));
            field->setBounds(row);
            area.removeFromTop(8);
        }
        area.removeFromTop(8);
        auto first = area.removeFromTop(34);
        for (auto* button : { &load_, &save_, &push_, &fetch_ }) {
            button->setBounds(first.removeFromLeft(158));
            first.removeFromLeft(10);
        }
        area.removeFromTop(10);
        auto second = area.removeFromTop(34);
        for (auto* button : { &pull_, &open_, &cancel_ }) {
            button->setBounds(second.removeFromLeft(158));
            second.removeFromLeft(10);
        }

        status_.setBounds(area);
    }

private:
    void refreshProvider()
    {
        const bool github = provider_.getSelectedId() == 2;
        projectLabel_.setText(github ? tr("GitHub 저장소") : tr("프로젝트 ID"), juce::dontSendNotification);
        project_.setTextToShowWhenEmpty(github ? "owner/repository" : "", workspaceColours::disabled);
        if (github) origin_.setText("https://github.com", false);
        else if (origin_.getText() == "https://github.com") origin_.clear();

        notice_.setText(github ? tr("GitHub CLI에서 gh auth login으로 계정을 연결하세요.")
            : tr("Ayotbi 협업 계정에서 로그인한 뒤 연결 정보를 입력하세요."), juce::dontSendNotification);
    }

    version::RemoteLink link() const
    {
        const bool github = provider_.getSelectedId() == 2;
        const auto project = project_.getText().trim().toStdString();
        return { github ? "https://github.com" : origin_.getText().trim().toStdString(),
            github ? std::string {} : project, branch_.getText().trim().toStdString(), github ? project : std::string {} };
    }

    void chooseDestination()
    {
        chooser_ = std::make_unique<juce::FileChooser>(tr("받은 프로젝트를 둘 상위 폴더"), juce::File::getSpecialLocation(juce::File::userDocumentsDirectory));
        const auto access = link();
        chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
            [safe = juce::Component::SafePointer(this), access](const juce::FileChooser& chooser) {
                if (safe == nullptr || !chooser.getResult().isDirectory()) return;
                const auto name = "Ayotbi-" + juce::String(access.githubRepository.empty() ? access.projectId : access.githubRepository).fromLastOccurrenceOf("/", false, false).substring(0, 24) + "-" + juce::Uuid().toString().substring(0, 8);
                safe->controller_.startRemoteTransfer(RemoteOperation::pull, access, chooser.getResult().getChildFile(name));
            });
    }

    void timerCallback() override
    {
        if (formFolder_ != controller_.folder()) {
            formFolder_ = controller_.folder();
            origin_.setText(juce::SystemStats::getEnvironmentVariable("AYOTBI_COLLABORATION_ORIGIN", {}), false);
            project_.clear();
            branch_.setText("main", false);
            revision_ = controller_.remoteLinkRevision();
        }

        const auto current = controller_.remoteLinkRevision();
        if (revision_ != current) {
            revision_ = current;
            if (const auto& link = controller_.remoteLink()) {
                provider_.setSelectedId(link->githubRepository.empty() ? 1 : 2, juce::dontSendNotification);
                refreshProvider();
                origin_.setText(juce::String(link->origin), false);
                project_.setText(juce::String(link->githubRepository.empty() ? link->projectId : link->githubRepository), false);
                branch_.setText(juce::String(link->branch), false);
            }
        }

        const bool ready = !controller_.busy() && !controller_.inputActive() && !controller_.playing();
        const auto& repository = controller_.versionRepository();
        const bool versioned = ready && repository && repository->initialised;
        for (auto* button : { &load_, &save_, &fetch_ }) button->setEnabled(versioned);
        push_.setEnabled(versioned && repository->head.has_value());
        pull_.setEnabled(ready);
        open_.setEnabled(ready && controller_.hasPulledProject());
        cancel_.setEnabled(controller_.remoteTransferring());
        const bool transferring = controller_.remoteTransferring();
        provider_.setEnabled(!transferring);
        origin_.setEnabled(!transferring && provider_.getSelectedId() != 2);
        project_.setEnabled(!transferring);
        branch_.setEnabled(!transferring);
        status_.setText(controller_.remoteStatus(), juce::dontSendNotification);
    }

    DesktopController& controller_;
    juce::ComboBox provider_;
    std::uint64_t revision_ = 0;
    juce::File formFolder_;
    juce::Label notice_, originLabel_ { {}, tr("협업 서버") }, projectLabel_ { {}, tr("프로젝트 식별자") },
        branchLabel_ { {}, tr("원격 브랜치") }, status_;
    juce::TextEditor origin_, project_, branch_;
    juce::TextButton load_ { tr("저장 연결 읽기") }, save_ { tr("연결 저장") }, push_ { tr("저장 버전 밀어넣기") },
        fetch_ { tr("원격 참조 가져오기") }, pull_ { tr("새 폴더에 내려받기") }, open_ { tr("받은 프로젝트 열기") },
        cancel_ { tr("전송 취소") };
    std::unique_ptr<juce::FileChooser> chooser_;
};

class RemoteSyncWindow final : public juce::DialogWindow {
public:
    explicit RemoteSyncWindow(DesktopController& controller) : DialogWindow(tr("원격 동기화"), workspaceColours::surface, true)
    {
        setUsingNativeTitleBar(true);
        setContentOwned(new RemoteSyncPanel(controller), true);
        centreWithSize(720, 390);
        setVisible(true);
    }

    void closeButtonPressed() override { setVisible(false); }
};

}

std::unique_ptr<juce::Component> createRemoteSyncPanel(DesktopController& controller)
{
    return std::make_unique<RemoteSyncPanel>(controller);
}

std::unique_ptr<juce::DialogWindow> createRemoteSyncWindow(DesktopController& controller)
{
    return std::make_unique<RemoteSyncWindow>(controller);
}

}
