#pragma once

#include "DesktopController.h"
#include "Icons.h"
#include "ScmChanges.h"

namespace ayotbi::desktop {

// The source control sidebar view, laid out like VS Code's: a title toolbar, the commit message box and primary
// action button, a "Changes" section listing changed musical objects, and the commit graph.
class SourceControlPanel final : public juce::Component, private juce::Timer {
public:
    explicit SourceControlPanel(DesktopController&);
    ~SourceControlPanel() override;

    void paint(juce::Graphics&) override;
    void resized() override;
    // Number of changed objects shown in the activity bar badge.
    [[nodiscard]] int changeCount() const { return static_cast<int>(rows_.size()); }
    void focusMessage();
    void setMessage(const juce::String&);
    [[nodiscard]] juce::String message() const;
    void commit();
    // Rebuilds the change rows when the controller has new results. Cheap when nothing changed.
    void refreshRows();

    std::function<void(std::unique_ptr<juce::Component>, juce::String title)> onOpenPanel;
    std::function<void(const project::MusicObject&)> onReveal;
    std::function<void(const project::MusicObject&)> onCompare;
    // Shows the controller's current comparison (for example two commits) in the compare editor.
    std::function<void()> onShowComparison;
    std::function<void()> onBranchPicker, onSync, onPush, onPull, onFetch, onPublish, onShowOutput, onCommandPalette;
    std::function<void(const std::string& commit, const juce::String& label)> onBranchFrom;

private:
    class MessageEditor;
    class Section;
    class ChangeList;
    class Graph;
    class MergeList;
    enum class Primary { initialise, commit, sync, publish };

    void timerCallback() override;
    void refreshState();
    void runPrimary();
    void draftCommitMessage();
    [[nodiscard]] bool canDraftCommitMessage() const;
    void showCommitMenu();
    void showMoreMenu();
    void showGraphFilter();
    void commitMerge();
    void commitWith(const version::Author&, const std::string& message);
    void askForAuthor(std::function<void(version::Author)>);
    [[nodiscard]] bool ready() const;

    DesktopController& controller_;
    // Declared before the child lists: their constructors already read the rows.
    std::vector<ChangeRow> rows_;
    juce::Label title_, notice_, status_;
    IconButton commitIcon_ { Icon::check, juce::String::fromUTF8("커밋 (⌘Enter)") };
    IconButton draftCommit_ { Icon::sparkle, juce::String::fromUTF8("AI로 커밋 메시지 작성") };
    IconButton refresh_ { Icon::refresh, juce::String::fromUTF8("새로고침") };
    IconButton more_ { Icon::more, juce::String::fromUTF8("보기 및 기타 작업…") };
    IconButton graphFilter_ { Icon::filter, juce::String::fromUTF8("그래프 브랜치 필터와 커밋 검색") };
    IconButton graphFetch_ { Icon::fetch, juce::String::fromUTF8("가져오기 (fetch)") };
    IconButton graphPull_ { Icon::pull, juce::String::fromUTF8("내려받기 (pull)") };
    IconButton graphPush_ { Icon::push, juce::String::fromUTF8("밀어넣기 (push)") };
    IconButton graphRefresh_ { Icon::refresh, juce::String::fromUTF8("그래프 새로고침") };
    IconButton graphCurrent_ { Icon::target, juce::String::fromUTF8("현재 커밋으로 이동") };
    IconButton discardAll_ { Icon::discard, juce::String::fromUTF8("모든 변경 취소") };
    std::unique_ptr<MessageEditor> message_;
    juce::TextButton primary_, dropdown_;
    std::unique_ptr<Section> changesHeader_, graphHeader_, mergeHeader_;
    std::unique_ptr<MergeList> merge_;
    std::unique_ptr<ChangeList> changes_;
    std::unique_ptr<Graph> graph_;
    Primary primaryAction_ = Primary::commit;
    std::uint64_t shownChanges_ = std::numeric_limits<std::uint64_t>::max();
    std::optional<std::string> commitFromHead_;
    bool commitDraftPending_ = false;
    bool committing_ = false, pushAfterCommit_ = false, syncAfterCommit_ = false;
    std::unique_ptr<juce::AlertWindow> authorDialog_;
    juce::String localStatus_, localStatusBase_;
    int shownConflicts_ = 0;
    void showLocalStatus(const juce::String&);
};

}
