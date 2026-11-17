#include "ReviewListPanel.h"

#include "../collaboration/NativeAccount.h"
#include "WorkspaceColours.h"

namespace ayotbi::desktop {
namespace {

juce::String tr(const char* text) { return juce::String::fromUTF8(text); }

juce::String stateName(const juce::String& value)
{
    if (value == "merged") return tr("병합됨");
    if (value == "stale") return tr("이전 검토");
    return tr("검토 중");
}

class ReviewListPanel final : public juce::Component {
public:
    explicit ReviewListPanel(DesktopController& controller) : controller_(controller)
    {
        setSize(660, 460);
        for (auto* button : { &refresh_, &open_ }) addAndMakeVisible(button);
        addAndMakeVisible(notice_);
        addAndMakeVisible(choices_);
        addAndMakeVisible(details_);
        addAndMakeVisible(status_);

        choices_.setTitle(tr("검토 선택"));
        choices_.setTextWhenNothingSelected(tr("제품 PR 선택"));
        details_.setTitle(tr("고정된 커밋과 상태"));
        details_.setMultiLine(true);
        details_.setReadOnly(true);
        refresh_.onClick = [this] { refresh(); };
        choices_.onChange = [this] { showSelection(); };
        open_.onClick = [this] {
            const int index = choices_.getSelectedItemIndex();
            if (!link_ || index < 0 || index >= static_cast<int>(reviews_.size())) return;
            const auto url = juce::URL(juce::String(link_->origin + "/review/" + link_->projectId + "/") +
                reviews_[static_cast<std::size_t>(index)].id);
            if (!url.launchInDefaultBrowser())
                status_.setText(tr("시스템 브라우저를 열지 못했습니다."), juce::dontSendNotification);
        };

        refresh();
    }

    void paint(juce::Graphics& g) override { g.fillAll(workspaceColours::surface); }

    void resized() override
    {
        auto area = getLocalBounds().reduced(20);
        notice_.setBounds(area.removeFromTop(54));
        auto buttons = area.removeFromTop(34);
        refresh_.setBounds(buttons.removeFromLeft(145));
        buttons.removeFromLeft(10);
        open_.setBounds(buttons.removeFromLeft(175));
        area.removeFromTop(10);
        choices_.setBounds(area.removeFromTop(32));
        area.removeFromTop(10);
        status_.setBounds(area.removeFromBottom(52));
        details_.setBounds(area);
    }

private:
    void refresh()
    {
        refresh_.setEnabled(false);
        open_.setEnabled(false);
        choices_.clear(juce::dontSendNotification);
        details_.clear();
        reviews_.clear();
        link_.reset();
        status_.setText(tr("원격 연결과 리뷰 목록을 확인합니다…"), juce::dontSendNotification);

        const auto safe = juce::Component::SafePointer(this);
        const auto folder = controller_.folder();
        const auto launched = juce::Thread::launch([safe, folder] {
            std::optional<version::RemoteLink> link;
            std::vector<collaboration::ReviewSummary> reviews;
            juce::String error;
            try {
                const auto text = folder.getFullPathName().toStdString();
                const auto result = version::readRemoteLink(std::filesystem::path(std::u8string(text.begin(), text.end())));
                if (const auto* saved = std::get_if<std::optional<version::RemoteLink>>(&result)) link = *saved;
                if (link && link->githubRepository.empty()) reviews = collaboration::readReviewSummaries(juce::String(link->origin), juce::String(link->projectId));
                else error = tr("원격 동기화 창에서 먼저 프로젝트 연결을 저장해주세요.");
            } catch (const collaboration::AccountError& failure) {
                error = std::string_view(failure.what()) == "no_session" || std::string_view(failure.what()) == "session_rejected"
                    ? tr("협업 계정에서 로그인해주세요.")
                    : tr("서버 연결과 프로젝트 접근 권한을 확인해주세요.");
            } catch (const std::exception&) {
                error = tr("리뷰 목록을 읽을 수 없습니다.");
            }

            juce::MessageManager::callAsync([safe, folder, settings = std::move(link), loaded = std::move(reviews), detail = std::move(error)] {
                if (safe == nullptr) return;
                safe->refresh_.setEnabled(true);
                if (safe->controller_.folder() != folder) {
                    safe->status_.setText(tr("프로젝트가 바뀌었습니다. 목록을 새로고침하세요."), juce::dontSendNotification);
                    return;
                }

                safe->link_ = settings;
                safe->reviews_ = loaded;
                for (std::size_t index = 0; index < loaded.size(); ++index)
                    safe->choices_.addItem(stateName(loaded[index].state) + " · " + loaded[index].title, static_cast<int>(index + 1));
                safe->status_.setText(detail.isNotEmpty() ? detail : tr("검토 ") + juce::String(loaded.size()) + tr("개"), juce::dontSendNotification);
                if (!loaded.empty()) safe->choices_.setSelectedItemIndex(0, juce::sendNotificationSync);
            });
        });
        if (!launched) {
            refresh_.setEnabled(true);
            status_.setText(tr("리뷰 조회 작업을 시작하지 못했습니다."), juce::dontSendNotification);
        }
    }

    void showSelection()
    {
        const int index = choices_.getSelectedItemIndex();
        const bool found = index >= 0 && index < static_cast<int>(reviews_.size());
        open_.setEnabled(found);
        if (!found) return;

        const auto& review = reviews_[static_cast<std::size_t>(index)];
        details_.setText(stateName(review.state) + "\n" + tr("작업 브랜치 · ") + review.branch + "\n\n" +
            tr("기준 · ") + review.base + "\n" + tr("변경 · ") + review.head +
            (review.state == "stale" ? "\n\n" + tr("이전 검토의 댓글과 비교를 웹에서 볼 수 있습니다.") : juce::String()), false);
    }

    DesktopController& controller_;
    juce::Label notice_ { {}, tr("원격 프로젝트의 고정 커밋과 검토 상태를 표시합니다.\n음악 변경과 WAV 비교, 댓글은 웹 리뷰에서 확인합니다.") }, status_;
    juce::TextButton refresh_ { tr("리뷰 새로고침") }, open_ { tr("웹 리뷰 열기") };
    juce::ComboBox choices_;
    juce::TextEditor details_;
    std::optional<version::RemoteLink> link_;
    std::vector<collaboration::ReviewSummary> reviews_;
};

class ReviewListWindow final : public juce::DialogWindow {
public:
    explicit ReviewListWindow(DesktopController& controller) : DialogWindow(tr("제품 PR"), workspaceColours::surface, true)
    {
        setUsingNativeTitleBar(true);
        setContentOwned(new ReviewListPanel(controller), true);
        centreWithSize(660, 460);
        setVisible(true);
    }

    void closeButtonPressed() override { setVisible(false); }
};

}

std::unique_ptr<juce::Component> createReviewListPanel(DesktopController& controller)
{
    return std::make_unique<ReviewListPanel>(controller);
}

std::unique_ptr<juce::DialogWindow> createReviewListWindow(DesktopController& controller)
{
    return std::make_unique<ReviewListWindow>(controller);
}

}
