#include "GitHubReviews.h"

#include "process/Command.h"
#include "storage/FileIO.h"

#include <nlohmann/json.hpp>
#include "WorkspaceColours.h"

namespace ayotbi::desktop {
namespace {

juce::String tr(const char* value) { return juce::String::fromUTF8(value); }
using Json = nlohmann::json;

std::filesystem::path filePath(const juce::File& file)
{
    const auto bytes = file.getFullPathName().toStdString();
    return std::filesystem::path(std::u8string(bytes.begin(), bytes.end()));
}

std::filesystem::path findCli(const process::Environment& environment)
{
#if JUCE_WINDOWS
    constexpr auto separator = ';';
    constexpr auto program = "gh.exe";
#else
    constexpr auto separator = ':';
    constexpr auto program = "gh";
#endif
    juce::StringArray locations;
    for (const auto& [key, value] : environment)
        if (juce::String(key).equalsIgnoreCase("PATH"))
            locations.addTokens(juce::String(value), juce::String::charToString(separator), {});

#if !JUCE_WINDOWS
    locations.add("/opt/homebrew/bin");
    locations.add("/usr/local/bin");
    locations.add("/usr/bin");
#endif
    for (const auto& location : locations) {
        if (!juce::File::isAbsolutePath(location)) continue;

        const auto file = juce::File(location).getChildFile(program);
        if (file.existsAsFile()) return filePath(file);
    }

    throw std::runtime_error("GitHub CLI를 설치하고 gh auth login으로 계정을 연결해주세요.");
}

juce::String cli(std::vector<std::string> args, const std::function<bool()>& cancelled)
{
    auto environment = process::currentEnvironment();
    const auto executable = findCli(environment).u8string();
    args.insert(args.begin(), std::string(executable.begin(), executable.end()));
    environment["GH_PROMPT_DISABLED"] = "1";
    environment["GH_HOST"] = "github.com";
    environment.erase("GH_REPO");
    environment.erase("GH_DEBUG");

    process::Command command;
    command.arguments = std::move(args);
    command.environment = std::move(environment);
    command.workingDirectory = filePath(juce::File::getSpecialLocation(juce::File::tempDirectory));
    command.timeoutMs = 30000;
    command.cancelled = cancelled;
    const auto result = process::run(command);
    if (!result.succeeded()) throw std::runtime_error(result.cancelled ? "GitHub 작업을 취소했습니다."
        : "GitHub 조회에 실패했습니다. CLI 로그인, 저장소 권한과 연결 상태를 확인해주세요.");

    return juce::String::fromUTF8(result.output.c_str()).trim();
}

struct PullRequest {
    juce::String title, state, base, head, sha, url, author;
    int number = 0;
    bool draft = false;
};

juce::String jsonText(const Json& row, const char* key)
{
    const auto value = row.at(key).get<std::string>();
    return juce::String::fromUTF8(value.c_str());
}

juce::String stateName(const PullRequest& review)
{
    if (review.state == "MERGED") return tr("병합됨");
    if (review.state == "CLOSED") return tr("닫힘");
    return review.draft ? tr("초안") : tr("열림");
}

class GitHubReviewsPanel final : public juce::Component {
public:
    explicit GitHubReviewsPanel(DesktopController& controller) : controller_(controller)
    {
        setSize(760, 330);
        for (auto* component : std::array<juce::Component*, 10> { &repo_, &filters_, &refresh_, &reviews_, &details_,
            &open_, &more_, &status_, &title_, &create_ }) addAndMakeVisible(*component);

        repo_.setTitle(tr("GitHub 저장소"));
        repo_.setTextToShowWhenEmpty("owner/repository", workspaceColours::disabled);
        if (const auto& link = controller_.remoteLink(); link && !link->githubRepository.empty())
            repo_.setText(juce::String(link->githubRepository), false);

        filters_.setTitle(tr("PR 상태"));
        filters_.addItemList({ tr("열림"), tr("검토 요청"), tr("내 PR"), tr("병합됨"), tr("닫힘") }, 1);
        filters_.setSelectedId(1, juce::dontSendNotification);
        filters_.onChange = [this] { refresh(false); };
        refresh_.onClick = [this] { refresh(false); };
        repo_.onReturnKey = [this] { refresh(false); };
        repo_.onTextChange = [this] {
            if (repo_.getText().trim().toStdString() == listedRepo_) return;

            rows_.clear();
            reviews_.clear(juce::dontSendNotification);
            more_.setEnabled(false);
            showSelection();
        };
        more_.onClick = [this] { refresh(true); };
        more_.setEnabled(false);
        reviews_.setTitle(tr("GitHub PR 선택"));
        reviews_.onChange = [this] { showSelection(); };
        details_.setTitle(tr("PR 설명과 커밋"));
        details_.setReadOnly(true);
        details_.setMultiLine(true);
        title_.setTitle(tr("Draft PR 제목"));
        title_.setTextToShowWhenEmpty(tr("Draft PR 제목"), workspaceColours::disabled);
        title_.setInputRestrictions(200);
        create_.onClick = [this] { createDraft(); };
        open_.setEnabled(false);
        open_.onClick = [this] {
            if (const auto* review = selected(); review && review->url.startsWith("https://github.com/"))
                juce::URL(review->url).launchInDefaultBrowser();
        };

        status_.setText(tr("GitHub CLI로 로그인한 계정과 저장소를 확인합니다."), juce::dontSendNotification);
    }

    ~GitHubReviewsPanel() override
    {
        if (cancelled_) cancelled_->store(true);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(12);
        auto row = area.removeFromTop(30);
        repo_.setBounds(row.removeFromLeft(280).reduced(2, 0));
        filters_.setBounds(row.removeFromLeft(138).reduced(2, 0));
        refresh_.setBounds(row.removeFromLeft(135).reduced(2, 0));
        more_.setBounds(row.removeFromLeft(120).reduced(2, 0));
        area.removeFromTop(6);
        row = area.removeFromTop(30);
        open_.setBounds(row.removeFromRight(165).reduced(2, 0));
        reviews_.setBounds(row.reduced(2, 0));
        area.removeFromTop(6);
        status_.setBounds(area.removeFromBottom(40));
        row = area.removeFromBottom(32);
        create_.setBounds(row.removeFromRight(172).reduced(2, 0));
        title_.setBounds(row.reduced(2, 0));
        details_.setBounds(area.reduced(2, 6));
    }

private:
    const PullRequest* selected() const
    {
        const auto index = reviews_.getSelectedItemIndex();
        return index < 0 || index >= static_cast<int>(rows_.size()) ? nullptr : &rows_[static_cast<std::size_t>(index)];
    }

    void showSelection()
    {
        const auto* review = selected();
        open_.setEnabled(review != nullptr);
        details_.setText(review ? review->title + "\n" + stateName(*review) + " · " + review->author
            + "\n" + review->head + " → " + review->base + "\nHEAD " + review->sha : juce::String(), false);
    }

    void setBusy(bool busy)
    {
        for (auto* component : std::array<juce::Component*, 5> { &repo_, &filters_, &refresh_, &title_, &create_ })
            component->setEnabled(!busy);

        more_.setEnabled(!busy && rows_.size() == static_cast<std::size_t>(limit_) && limit_ < 100);
    }

    void refresh(bool more)
    {
        const auto repository = repo_.getText().trim().toStdString();
        if (!version::validGitHubRepository(repository)) {
            status_.setText(tr("저장소를 owner/repository 형식으로 입력해주세요."), juce::dontSendNotification);
            return;
        }

        const auto filter = filters_.getSelectedId();
        limit_ = more && listedRepo_ == repository ? std::min(100, limit_ + 20) : 20;
        const auto limit = limit_;
        listedRepo_ = repository;
        const auto selectedNumber = selected() ? selected()->number : 0;
        const auto cancel = std::make_shared<std::atomic_bool>(false);
        cancelled_ = cancel;
        setBusy(true);
        status_.setText(tr("GitHub PR을 읽는 중…"), juce::dontSendNotification);

        if (!juce::Thread::launch([safe = juce::Component::SafePointer(this), cancel, repository, filter, limit, selectedNumber] {
            std::vector<PullRequest> rows;
            juce::String status;
            try {
                const auto shouldCancel = [cancel] { return cancel->load(); };
                const auto login = cli({ "api", "user", "--hostname", "github.com", "--jq", ".login" }, shouldCancel);
                std::vector<std::string> args { "pr", "list", "--repo", "github.com/" + repository, "--limit", std::to_string(limit),
                    "--state", filter == 4 ? "merged" : filter == 5 ? "closed" : "open",
                    "--json", "number,title,state,isDraft,baseRefName,headRefName,headRefOid,url,author" };
                if (filter == 2) args.insert(args.end(), { "--search", "review-requested:@me" });
                if (filter == 3) args.insert(args.end(), { "--author", "@me" });

                const auto loaded = Json::parse(cli(std::move(args), shouldCancel).toStdString());
                for (const auto& row : loaded) {
                    const auto author = row.value("author", Json::object());
                    rows.push_back({ jsonText(row, "title"), jsonText(row, "state"), jsonText(row, "baseRefName"),
                        jsonText(row, "headRefName"), jsonText(row, "headRefOid"), jsonText(row, "url"),
                        juce::String(author.is_object() ? author.value("login", std::string {}) : std::string {}),
                        row.at("number").get<int>(), row.at("isDraft").get<bool>() });
                }

                status = login + " · " + juce::String(rows.size()) + tr("개 · ") + juce::Time::getCurrentTime().formatted("%H:%M");
            } catch (const std::exception& error) {
                status = tr(error.what());
            }

            juce::MessageManager::callAsync([safe, cancel, loadedRows = std::move(rows), status, selectedNumber]() mutable {
                if (!safe || cancel->load()) return;

                safe->rows_ = std::move(loadedRows);
                safe->reviews_.clear(juce::dontSendNotification);
                int selectedId = safe->rows_.empty() ? 0 : 1;
                for (std::size_t index = 0; index < safe->rows_.size(); ++index) {
                    const auto& review = safe->rows_[index];
                    const auto id = static_cast<int>(index) + 1;
                    safe->reviews_.addItem("#" + juce::String(review.number) + " · " + stateName(review) + " · " + review.title, id);
                    if (review.number == selectedNumber) selectedId = id;
                }

                safe->reviews_.setSelectedId(selectedId, juce::dontSendNotification);
                safe->showSelection();
                safe->status_.setText(status, juce::dontSendNotification);
                safe->setBusy(false);
            });
        })) {
            setBusy(false);
            status_.setText(tr("GitHub 조회 작업을 시작할 수 없습니다."), juce::dontSendNotification);
        }
    }

    void createDraft()
    {
        const auto& link = controller_.remoteLink();
        const auto& local = controller_.versionRepository();
        const auto repository = repo_.getText().trim().toStdString();
        const auto title = title_.getText().trim().toStdString();
        if (!link || link->githubRepository != repository || !local || !local->head || controller_.dirty()
            || !local->committedSourceHash || controller_.storedDocumentHash() != local->committedSourceHash || title.empty()) {
            status_.setText(tr("GitHub 연결을 저장하고 버전을 기록·전송한 뒤 제목을 입력해주세요."), juce::dontSendNotification);
            return;
        }

        const auto branch = link->branch;
        const auto head = *local->head;
        const auto cancel = std::make_shared<std::atomic_bool>(false);
        cancelled_ = cancel;
        setBusy(true);
        status_.setText(tr("원격 브랜치와 Draft PR 대상을 확인합니다…"), juce::dontSendNotification);

        if (!juce::Thread::launch([safe = juce::Component::SafePointer(this), cancel, repository, title, branch, head] {
            juce::String status;
            try {
                const auto shouldCancel = [cancel] { return cancel->load(); };
                const auto repo = "github.com/" + repository;
                const auto base = cli({ "repo", "view", repo, "--json", "defaultBranchRef", "--jq", ".defaultBranchRef.name" },
                    shouldCancel).toStdString();
                const auto ref = cli({ "api", "repos/" + repository + "/git/ref/heads/" + branch,
                    "--hostname", "github.com", "--jq", ".object.sha" }, shouldCancel);
                if (base.empty() || base == branch || ref.toStdString() != head)
                    throw std::runtime_error("전송한 작업 브랜치의 커밋과 로컬 기록을 확인해주세요.");

                status = cli({ "pr", "create", "--repo", repo, "--base", base, "--head", branch, "--title", title,
                    "--body", "Ayotbi project snapshot: " + head, "--draft" }, shouldCancel);
            } catch (const std::exception& error) {
                status = tr(error.what());
            }

            juce::MessageManager::callAsync([safe, cancel, status] {
                if (!safe || cancel->load()) return;

                safe->status_.setText(status, juce::dontSendNotification);
                safe->setBusy(false);
            });
        })) {
            setBusy(false);
            status_.setText(tr("Draft PR 작업을 시작할 수 없습니다."), juce::dontSendNotification);
        }
    }

    DesktopController& controller_;
    juce::TextEditor repo_, details_, title_;
    juce::ComboBox filters_, reviews_;
    juce::Label status_;
    juce::TextButton refresh_ { tr("PR 새로고침") }, more_ { tr("더 보기") }, open_ { tr("GitHub에서 열기") },
        create_ { tr("Draft PR 만들기") };
    std::vector<PullRequest> rows_;
    std::string listedRepo_;
    int limit_ = 20;
    std::shared_ptr<std::atomic_bool> cancelled_;
};

}

std::string githubCredential(const std::function<bool()>& cancelled)
{
    return cli({ "auth", "token", "--hostname", "github.com" }, cancelled).toStdString();
}

std::unique_ptr<juce::Component> createGitHubReviewsPanel(DesktopController& controller)
{
    return std::make_unique<GitHubReviewsPanel>(controller);
}

}
