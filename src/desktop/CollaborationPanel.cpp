#include "CollaborationPanel.h"

#include "../collaboration/NativeAccount.h"
#include "WorkspaceColours.h"

namespace ayotbi::desktop {
namespace {

juce::String tr(const char* text) { return juce::String::fromUTF8(text); }

juce::String errorText(std::string_view code)
{
    if (code == "invalid_login_settings") return tr("HTTPS 서버 주소와 초대 코드를 확인하세요.");
    if (code == "network_unavailable") return tr("서버에 연결할 수 없습니다.");
    if (code == "server_rejected") return tr("서버가 요청을 거절했습니다.");
    if (code == "session_rejected") return tr("세션이 만료되었거나 해제되었습니다. 다시 로그인하세요.");
    if (code == "no_session") return tr("이 서버에 저장된 로그인 정보가 없습니다.");
    if (code == "credential_store_unavailable") return tr("운영체제 자격 증명 저장소에 접근하지 못했습니다.");
    if (code == "login_expired") return tr("로그인 대기 시간이 지났습니다.");
    if (code == "login_cancelled") return tr("로그인을 취소했습니다.");
    if (code == "callback_unavailable") return tr("브라우저 응답을 받을 로컬 연결을 열지 못했습니다.");

    return tr("서버 응답을 처리하지 못했습니다.");
}

juce::String roleText(const juce::String& role)
{
    if (role == "owner") return tr("소유자");
    if (role == "editor") return tr("편집자");
    return tr("리뷰어");
}

class CollaborationPanel final : public juce::Component {
public:
    CollaborationPanel()
    {
        setSize(600, 420);
        addAndMakeVisible(originLabel_);
        addAndMakeVisible(inviteLabel_);
        addAndMakeVisible(origin_);
        addAndMakeVisible(invite_);
        addAndMakeVisible(account_);
        addAndMakeVisible(status_);
        addAndMakeVisible(projects_);
        for (auto* button : { &login_, &refresh_, &logout_, &cancel_ })
            addAndMakeVisible(button);

        origin_.setTitle(tr("협업 서버 주소"));
        origin_.setTextToShowWhenEmpty("https://collaboration.example", workspaceColours::disabled);
        origin_.setInputRestrictions(253);
        origin_.setText(juce::SystemStats::getEnvironmentVariable("AYOTBI_COLLABORATION_ORIGIN", {}), false);
        invite_.setTitle(tr("초대 코드"));
        invite_.setPasswordCharacter(juce::juce_wchar(0x2022));
        invite_.setInputRestrictions(43, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-");
        projects_.setTitle(tr("참여 프로젝트와 권한"));
        projects_.setMultiLine(true);
        projects_.setReadOnly(true);
        projects_.setScrollbarsShown(true);

        login_.onClick = [this] { beginLogin(); };
        refresh_.onClick = [this] {
            const auto origin = origin_.getText().trim();
            run([origin](const auto&) { return collaboration::readAccount(origin); });
        };
        logout_.onClick = [this] {
            const auto origin = origin_.getText().trim();
            run([origin](const auto&) {
                collaboration::revokeAccount(origin);
                return collaboration::RemoteAccount {};
            });
        };
        cancel_.onClick = [this] { cancelLogin(); };
        origin_.onTextChange = [this] {
            setAccount({});
            status_.setText(tr("서버에 로그인하거나 저장된 세션을 확인하세요."), juce::dontSendNotification);
        };

        setBusy(false);
        status_.setText(tr("서버에 로그인하거나 저장된 세션을 확인하세요."), juce::dontSendNotification);
    }

    ~CollaborationPanel() override { cancelLogin(); }

    void cancelLogin()
    {
        if (cancelled_)
            cancelled_->store(true);
    }

    void paint(juce::Graphics& g) override { g.fillAll(workspaceColours::surface); }

    void resized() override
    {
        auto area = getLocalBounds().reduced(20);
        auto originRow = area.removeFromTop(34);
        originLabel_.setBounds(originRow.removeFromLeft(120));
        origin_.setBounds(originRow);
        area.removeFromTop(8);
        auto inviteRow = area.removeFromTop(34);
        inviteLabel_.setBounds(inviteRow.removeFromLeft(120));
        invite_.setBounds(inviteRow);
        area.removeFromTop(12);

        auto buttons = area.removeFromTop(34);
        for (auto* button : { &login_, &refresh_, &logout_, &cancel_ }) {
            button->setBounds(buttons.removeFromLeft(132));
            buttons.removeFromLeft(8);
        }

        status_.setBounds(area.removeFromTop(42));
        account_.setBounds(area.removeFromTop(30));
        projects_.setBounds(area);
    }

private:
    using Work = std::function<collaboration::RemoteAccount(const std::atomic_bool&)>;

    void beginLogin()
    {
        try {
            auto login = std::make_shared<collaboration::NativeLogin>(origin_.getText().trim(), invite_.getText());
            if (!login->browserUrl().launchInDefaultBrowser()) {
                status_.setText(tr("시스템 브라우저를 열지 못했습니다."), juce::dontSendNotification);
                return;
            }

            invite_.clear();
            run([flow = std::move(login)](const auto& cancelled) { return flow->finish(cancelled); }, true);
        } catch (const collaboration::AccountError& error) {
            status_.setText(errorText(error.what()), juce::dontSendNotification);
        }
    }

    void run(Work work, bool login = false)
    {
        if (cancelled_) return;

        cancelled_ = std::make_shared<std::atomic_bool>(false);
        setBusy(true, login);
        status_.setText(tr(login ? "시스템 브라우저에서 로그인을 완료하세요." : "서버에 연결하는 중입니다."), juce::dontSendNotification);

        const auto safe = juce::Component::SafePointer(this);
        const auto launched = juce::Thread::launch([safe, cancelled = cancelled_, task = std::move(work)] {
            std::optional<collaboration::RemoteAccount> result;
            juce::String error;
            try {
                result = task(*cancelled);
            } catch (const collaboration::AccountError& failure) {
                error = errorText(failure.what());
            } catch (...) {
                error = errorText({});
            }

            juce::MessageManager::callAsync([safe, completed = std::move(result), detail = std::move(error)] {
                if (safe == nullptr) return;
                safe->cancelled_.reset();
                safe->setBusy(false);
                if (completed) {
                    safe->setAccount(*completed);
                    safe->status_.setText(tr(completed->email.isNotEmpty() ? "서버 세션 확인 완료" : "로그아웃 완료"), juce::dontSendNotification);
                } else {
                    safe->status_.setText(detail, juce::dontSendNotification);
                }
            });
        });
        if (!launched) {
            cancelled_.reset();
            setBusy(false);
            status_.setText(tr("로그인 작업을 시작할 수 없습니다."), juce::dontSendNotification);
        }
    }

    void setBusy(bool busy, bool login = false)
    {
        for (auto* button : { &login_, &refresh_, &logout_ })
            button->setEnabled(!busy);
        origin_.setEnabled(!busy);
        invite_.setEnabled(!busy);
        cancel_.setEnabled(busy && login);
    }

    void setAccount(const collaboration::RemoteAccount& account)
    {
        account_.setText(account.email.isEmpty() ? tr("확인된 계정 없음") : tr("계정 · ") + account.email, juce::dontSendNotification);
        juce::String lines;
        for (const auto& project : account.projects)
            lines += project.title + " · " + roleText(project.role) + "\n" + project.id + "\n\n";
        projects_.setText(lines, false);
    }

    juce::Label originLabel_ { {}, tr("협업 서버") }, inviteLabel_ { {}, tr("초대 코드 (선택)") },
        account_ { {}, tr("확인된 계정 없음") }, status_;
    juce::TextEditor origin_, invite_, projects_;
    juce::TextButton login_ { tr("브라우저 로그인") }, refresh_ { tr("세션 확인") }, logout_ { tr("로그아웃") }, cancel_ { tr("로그인 취소") };
    std::shared_ptr<std::atomic_bool> cancelled_;
};

class CollaborationWindow final : public juce::DialogWindow {
public:
    CollaborationWindow() : DialogWindow(tr("협업 계정"), workspaceColours::surface, true)
    {
        setUsingNativeTitleBar(true);
        setContentOwned(new CollaborationPanel(), true);
        centreWithSize(600, 420);
        setVisible(true);
    }

    void closeButtonPressed() override
    {
        static_cast<CollaborationPanel*>(getContentComponent())->cancelLogin();
        setVisible(false);
    }
};

}

std::unique_ptr<juce::Component> createCollaborationPanel()
{
    return std::make_unique<CollaborationPanel>();
}

std::unique_ptr<juce::DialogWindow> createCollaborationWindow()
{
    return std::make_unique<CollaborationWindow>();
}

}
