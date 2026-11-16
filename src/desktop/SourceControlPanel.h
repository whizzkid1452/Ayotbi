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
    std::function<void()> onBranchPicker, onSync, onPush, onPublish, onShowOutput, onCommandPalette;

private:
    class MessageEditor;
    class Section;
    class ChangeList;
    class Graph;
    enum class Primary { initialise, commit, sync, publish };

    void timerCallback() override;
    void refreshState();
    void runPrimary();
    void showCommitMenu();
    void showMoreMenu();
    void commitWith(const version::Author&, const std::string& message);
    void askForAuthor(std::function<void(version::Author)>);
    [[nodiscard]] bool ready() const;

    DesktopController& controller_;
    // Declared before the child lists: their constructors already read the rows.
    std::vector<ChangeRow> rows_;
    juce::Label title_, notice_, status_;
    IconButton commitIcon_ { Icon::check, juce::String::fromUTF8("커밋 (⌘Enter)") };
    IconButton refresh_ { Icon::refresh, juce::String::fromUTF8("새로고침") };
    IconButton more_ { Icon::more, juce::String::fromUTF8("보기 및 기타 작업…") };
    std::unique_ptr<MessageEditor> message_;
    juce::TextButton primary_, dropdown_;
    std::unique_ptr<Section> changesHeader_, graphHeader_;
    std::unique_ptr<ChangeList> changes_;
    std::unique_ptr<Graph> graph_;
    Primary primaryAction_ = Primary::commit;
    std::uint64_t shownChanges_ = std::numeric_limits<std::uint64_t>::max();
    std::optional<std::string> commitFromHead_;
    bool committing_ = false, pushAfterCommit_ = false, syncAfterCommit_ = false;
    std::unique_ptr<juce::AlertWindow> authorDialog_;
    juce::String localStatus_, localStatusBase_;
    void showLocalStatus(const juce::String&);
};

}
