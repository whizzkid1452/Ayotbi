#include "SamtdiPublishPanel.h"

#if JUCE_MAC

#include "WorkspaceColours.h"
#include "collaboration/NativeAccount.h"

namespace ayotbi::desktop {
namespace {

juce::String tr(const char* text) { return juce::String::fromUTF8(text); }

juce::String publishError(const std::string_view code)
{
    if (code == "no_session" || code == "session_rejected") return tr("협업 계정에서 사맛디에 로그인하고 다시 시도하세요.");
    if (code == "upload_session_expired") return tr("전송 세션이 만료됐습니다. 같은 렌더로 다시 게시할 수 있습니다.");
    if (code == "invalid_publish_audio") return tr("500 MB 이하의 WAV 믹스를 선택하세요.");
    if (code == "render_transfer_failed") return tr("파일을 전송하지 못했습니다. 렌더를 유지했습니다. 다시 시도하세요.");
    if (code == "publish_cancelled") return tr("게시를 중단했습니다.");
    return tr("게시를 완료하지 못했습니다. 사맛디 연결과 대상 권한을 확인하세요.");
}

class SamtdiPublishPanel final : public juce::Component, private juce::Timer {
public:
    explicit SamtdiPublishPanel(juce::File folder) : folder_(std::move(folder))
    {
        setSize(560, 467);
        for (auto* control : std::initializer_list<juce::Component*>{
            &source_, &origin_, &connect_, &project_, &target_, &title_, &commit_, &review_, &publish_, &cancel_, &status_, &open_ })
            addAndMakeVisible(*control);

        source_.setText(tr("렌더 · ") + folder_.getFileName(), juce::dontSendNotification);
        origin_.setTitle(tr("사맛디 서버 주소"));
        origin_.setText(juce::SystemStats::getEnvironmentVariable("AYOTBI_COLLABORATION_ORIGIN", {}), false);
        origin_.setTextToShowWhenEmpty("https://samtdi.example.com", workspaceColours::secondary);
        project_.setTitle(tr("사맛디 프로젝트"));
        project_.setTextWhenNothingSelected(tr("프로젝트 선택"));
        target_.setTitle(tr("게시 대상 음원"));
        target_.setTextWhenNothingSelected(tr("게시 대상 선택"));
        title_.setTitle(tr("새 음원 이름"));
        title_.setTextToShowWhenEmpty(tr("새 음원 이름"), workspaceColours::secondary);
        title_.setInputRestrictions(160);
        commit_.setTitle(tr("원본 커밋 (선택)"));
        commit_.setTextToShowWhenEmpty(tr("원본 커밋 SHA (선택)"), workspaceColours::secondary);
        commit_.setInputRestrictions(40, "0123456789abcdef");
        review_.setTitle(tr("원본 리뷰 ID (선택)"));
        review_.setTextToShowWhenEmpty(tr("원본 리뷰 ID (선택)"), workspaceColours::secondary);
        review_.setInputRestrictions(36, "0123456789abcdef-");
        status_.setJustificationType(juce::Justification::centredLeft);

        connect_.onClick = [this] { connect(); };
        origin_.onTextChange = [this] {
            projects_.clear(); items_.clear();
            project_.clear(juce::dontSendNotification);
            target_.clear(juce::dontSendNotification);
            publishedUrl_.clear();
            updateControls();
        };
        project_.onChange = [this] { loadItems(); };
        target_.onChange = [this] { updateControls(); };
        title_.onTextChange = [this] { updateControls(); };
        publish_.onClick = [this] { publish(); };
        cancel_.onClick = [this] { if (job_) job_->cancelled.store(true); };
        open_.onClick = [this] {
            if (publishedUrl_.isNotEmpty())
                juce::URL(publishedUrl_).launchInDefaultBrowser();
        };

        updateControls();
        startTimerHz(5);
        if (collaboration::validOrigin(origin_.getText().trim()))
            connect();
    }

    ~SamtdiPublishPanel() override
    {
        if (job_)
            job_->cancelled.store(true);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(20);
        source_.setBounds(area.removeFromTop(33));
        auto server = area.removeFromTop(33);
        connect_.setBounds(server.removeFromRight(130));
        origin_.setBounds(server.withTrimmedRight(8));
        for (auto* control : std::initializer_list<juce::Component*>{ &project_, &target_, &title_, &commit_, &review_ }) {
            area.removeFromTop(8);
            control->setBounds(area.removeFromTop(33));
        }
        area.removeFromTop(8);
        auto actions = area.removeFromTop(36);
        publish_.setBounds(actions.removeFromLeft(140));
        cancel_.setBounds(actions.removeFromLeft(104).withTrimmedLeft(8));
        open_.setBounds(actions.removeFromLeft(170).withTrimmedLeft(8));
        status_.setBounds(area.removeFromTop(84));
    }

    void paint(juce::Graphics& graphics) override { graphics.fillAll(workspaceColours::surface); }

private:
    struct Job {
        std::atomic_bool cancelled { false };
        std::atomic_int progress { 0 };
        bool publishing = false;
    };

    template<class Result, class Work, class Done>
    void run(Work work, Done done, bool publishing = false)
    {
        if (job_)
            return;

        job_ = std::make_shared<Job>();
        job_->publishing = publishing;
        updateControls();
        status_.setText(tr(publishing ? "렌더 파일과 스냅샷을 확인 중입니다." : "사맛디에 연결 중입니다."), juce::dontSendNotification);

        const auto safe = juce::Component::SafePointer(this);
        const auto started = juce::Thread::launch([safe, job = job_, execute = std::move(work), deliver = std::move(done)]() mutable {
            std::optional<Result> result;
            std::string error;
            try {
                result = execute(*job);
            } catch (const collaboration::AccountError& failure) {
                error = failure.what();
            } catch (const std::exception&) {
                error = "server_rejected";
            }

            juce::MessageManager::callAsync([safe, completed = std::move(result), failureCode = std::move(error), onSuccess = std::move(deliver)]() mutable {
                if (safe == nullptr)
                    return;

                safe->job_.reset();
                if (completed) {
                    onSuccess(*safe, std::move(*completed));
                } else {
                    if (failureCode == "upload_session_expired")
                        safe->retry_ = juce::Uuid().toString();
                    safe->status_.setText(publishError(failureCode), juce::dontSendNotification);
                }
                safe->updateControls();
            });
        });
        if (!started) {
            job_.reset();
            updateControls();
            status_.setText(tr("게시 작업을 시작하지 못했습니다."), juce::dontSendNotification);
        }
    }

    void connect()
    {
        const auto origin = origin_.getText().trim();
        if (!collaboration::validOrigin(origin)) {
            status_.setText(tr("사맛디 서버 주소를 확인하세요."), juce::dontSendNotification);
            return;
        }

        run<collaboration::RemoteAccount>([origin](Job&) { return collaboration::readAccount(origin); },
            [](SamtdiPublishPanel& panel, collaboration::RemoteAccount account) {
                panel.projects_.clear();
                panel.items_.clear();
                panel.project_.clear(juce::dontSendNotification);
                panel.target_.clear(juce::dontSendNotification);
                for (auto& project : account.projects) {
                    if (project.role == "owner" || project.role == "editor") {
                        panel.projects_.push_back(std::move(project));
                        panel.project_.addItem(panel.projects_.back().title, static_cast<int>(panel.projects_.size()));
                    }
                }
                panel.status_.setText(tr(panel.projects_.empty() ? "게시할 수 있는 프로젝트가 없습니다." : "게시할 프로젝트를 선택하세요."),
                    juce::dontSendNotification);
            });
    }

    void loadItems()
    {
        const auto index = project_.getSelectedItemIndex();
        if (index < 0)
            return;

        items_.clear();
        target_.clear(juce::dontSendNotification);
        const auto origin = origin_.getText().trim();
        const auto id = projects_[static_cast<std::size_t>(index)].id;
        run<std::vector<collaboration::PublishItem>>(
            [origin, id](Job& job) { return collaboration::readPublishItems(origin, id, job.cancelled); },
            [](SamtdiPublishPanel& panel, std::vector<collaboration::PublishItem> items) {
                panel.items_ = std::move(items);
                panel.target_.addItem(tr("새 음원으로 등록"), 1);
                for (std::size_t itemIndex = 0; itemIndex < panel.items_.size(); ++itemIndex)
                    panel.target_.addItem(panel.items_[itemIndex].title, static_cast<int>(itemIndex) + 2);
                panel.target_.setSelectedId(1, juce::dontSendNotification);
                panel.status_.setText(tr("새 음원이나 수정본을 추가할 음원을 선택하세요."), juce::dontSendNotification);
            });
    }

    void publish()
    {
        const auto projectIndex = project_.getSelectedItemIndex();
        const auto targetIndex = target_.getSelectedItemIndex();
        if (projectIndex < 0 || targetIndex < 0)
            return;

        collaboration::PublishRenderRequest request { origin_.getText().trim(),
            projects_[static_cast<std::size_t>(projectIndex)].id,
            targetIndex == 0 ? juce::String() : items_[static_cast<std::size_t>(targetIndex - 1)].id,
            title_.getText(), commit_.getText(), review_.getText(), retry_, folder_ };
        run<juce::String>(
            [input = std::move(request)](Job& job) { return collaboration::publishRender(input, job.cancelled, job.progress); },
            [](SamtdiPublishPanel& panel, juce::String url) {
                panel.publishedUrl_ = std::move(url);
                panel.status_.setText(tr("게시했습니다. 사맛디에서 처리 상태와 원본 스냅샷을 확인할 수 있습니다."), juce::dontSendNotification);
            }, true);
    }

    void updateControls()
    {
        const bool busy = job_ != nullptr;
        const bool newItem = target_.getSelectedId() == 1;
        origin_.setEnabled(!busy);
        connect_.setEnabled(!busy);
        project_.setEnabled(!busy && !projects_.empty());
        target_.setEnabled(!busy && target_.getNumItems() > 0);
        title_.setEnabled(!busy && newItem);
        commit_.setEnabled(!busy);
        review_.setEnabled(!busy);
        publish_.setEnabled(!busy && target_.getSelectedId() > 0 && (!newItem || title_.getText().trim().isNotEmpty()));
        cancel_.setEnabled(busy);
        open_.setEnabled(!busy && publishedUrl_.isNotEmpty());
    }

    void timerCallback() override
    {
        if (!job_ || !job_->publishing)
            return;
        const auto progress = job_->progress.load();
        if (progress > 100)
            status_.setText(tr("음원 버전을 등록하고 있습니다."), juce::dontSendNotification);
        else if (progress > 0)
            status_.setText(tr("파일 전송 중 · ") + juce::String(progress) + "%", juce::dontSendNotification);
    }

    juce::File folder_;
    juce::String publishedUrl_, retry_;
    std::vector<collaboration::RemoteProject> projects_;
    std::vector<collaboration::PublishItem> items_;
    std::shared_ptr<Job> job_;
    juce::Label source_, status_;
    juce::TextEditor origin_, title_, commit_, review_;
    juce::ComboBox project_, target_;
    juce::TextButton connect_ { tr("프로젝트 불러오기") }, publish_ { tr("사맛디에 게시") }, cancel_ { tr("취소") }, open_ { tr("웹에서 열기") };
};

}

void showSamtdiPublishPanel(juce::Component& owner, const juce::File& folder)
{
    juce::DialogWindow::LaunchOptions options;
    options.dialogTitle = tr("어엿비 렌더를 사맛디에 게시");
    options.dialogBackgroundColour = workspaceColours::surface;
    options.content.setOwned(new SamtdiPublishPanel(folder));
    options.componentToCentreAround = &owner;
    options.useNativeTitleBar = true;
    options.escapeKeyTriggersCloseButton = true;
    options.launchAsync();
}

}

#endif
