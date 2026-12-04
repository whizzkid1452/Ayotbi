#pragma once

#include "AyotbiLook.h"
#include "BrowserPanel.h"
#include "CompareEditor.h"
#include "ControlBar.h"
#include "ShellParts.h"
#include "Timeline.h"
#include "SourceControlPanel.h"
#include "ShortcutSettings.h"

#include <functional>
#include <utility>

namespace ayotbi::desktop {

struct WorkspaceLayout;
class ControlCommands;
class ControlServer;

// The single main window. Fixed regions: menu bar, transport, activity bar and sidebar on the left,
// the arrangement in the centre with a resizable detail area under it, an AI panel on the right, and a status bar along the bottom.
class Workspace final : public juce::Component, public juce::FileDragAndDropTarget, public juce::MenuBarModel,
    public juce::DragAndDropContainer,
    private juce::Timer {
public:
    static constexpr int defaultWidth = 1460;
    static constexpr int defaultHeight = 760;
    // Application Support folder for user preferences. Visual tests point this elsewhere to keep user settings intact.
    static inline juce::String settingsFolder { "Ayotbi" };

    explicit Workspace(juce::File folder, bool demo = false, bool isolated = false);
    ~Workspace() override;

    void startControl();
    void setCheckForUpdates(std::function<bool()> action) { checkForUpdates_ = std::move(action); }
    void paint(juce::Graphics&) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress&) override;
    bool isInterestedInFileDrag(const juce::StringArray&) override { return true; }
    void filesDropped(const juce::StringArray&, int, int) override;
    [[nodiscard]] bool canClose() const { return !controller_.busy() && !controller_.inputActive() && !controller_.hasPendingMidiBackup() && controller_.canCloseWithoutSaving(); }
    void save(DesktopController::SaveCompletion completion = {}) { controller_.requestSave(std::move(completion)); }
    [[nodiscard]] bool canSave() const { return controller_.canSaveProject() && !controller_.hasPendingMidiBackup(); }
    [[nodiscard]] DesktopController& controller() { return controller_; }
    enum class DetailTab { clip, device, mixer, automation, takes };
    void showSidebar(SidebarView);
    void openDetail(DetailTab);
    // Opens the branch picker the status bar branch item shows.
    void showBranchPicker() { requestBranchPicker(); }
    void showCommandPalette() { openCommandPalette(); }
    void showAssistant();
    void showComparison() { openCompare(std::nullopt, true); }
    [[nodiscard]] Timeline& timeline() { return timeline_; }
    [[nodiscard]] SidebarView sidebarView() const { return sidebarView_; }
    juce::StringArray getMenuBarNames() override;
    juce::PopupMenu getMenuForIndex(int, const juce::String&) override;
    void menuItemSelected(int, int) override {}

private:
    std::function<bool()> checkForUpdates_;
    void timerCallback() override;
    bool playComputerKey(const juce::KeyPress&);
    void releaseComputerKeys();
    void refresh();
    void refreshTimeline();
    void refreshProjectPreferences();
    void storeProjectPreferences();
    void storeLayoutPreferences();
    void refreshSourceControlStatus();
    void showStatus(const juce::String&);
    void chooseAssistantDiagnosticTask();
    void saveAssistantDiagnosticTask(std::string task);
    void revealObject(const project::MusicObject&);
    void openCompare(std::optional<project::MusicObject>, bool startComparison);
    void showEditor(bool compare);
    void closeCompare();
    void requestBranchPicker();
    void openBranchPicker();
    void askBranchName(std::optional<std::string> commit, juce::String origin);
    void openCommandPalette();

    [[nodiscard]] bool isDetailTab(const juce::TextButton*) const;
    void showDetail(juce::TextButton&);
    void toggleDetail();
    void layoutMenuBar(juce::Rectangle<int>);
    void layoutTransport(juce::Rectangle<int>);
    void layoutEditActions(juce::Rectangle<int>);
    void layoutDock(juce::Rectangle<int>&);
    void layoutAssistant(juce::Rectangle<int>);
    void closeAssistant();
    void restoreDetailHeight();
    void showTool(std::unique_ptr<juce::Component>, juce::TextButton* tab = nullptr, juce::String title = {});
    void closeTool();
    void chooseOpenProject(bool selectFolder = false, juce::File startingFolder = {});
    void choosePackDestination();
    void chooseSaveDestination(bool saveAs, DesktopController::SaveCompletion = {});
    void showMissingMedia();
    void showShortcutSettings();
    void showProjectTemplates();
    void showWorkspaceLayouts();
    void saveWorkspaceLayout();
    void chooseLayoutToDelete();
    [[nodiscard]] WorkspaceLayout captureWorkspaceLayout() const;
    void applyWorkspaceLayout(const WorkspaceLayout&);
    void createDefaultProject();
    void createFromTemplate(const juce::String& id);
    void saveProjectTemplate();
    void chooseTemplateDefault();
    void chooseTemplateArchive(bool archive);
    [[nodiscard]] juce::File templateFolder(const juce::String& id) const;
    void runShortcut(ShortcutAction);
    void movePlayheadByBars(int offset);
    void bounceSelectedTrack();
    [[nodiscard]] juce::String shortcutLabel(ShortcutAction) const;
    void selectInputTrack(const project::Id&, bool monitor);
    [[nodiscard]] std::vector<project::Id> armedAudioTracks() const;
    [[nodiscard]] project::Id armedMidiTrack() const;
    void toggleRecord();
    void openProject(const juce::File&);
    void applyCrossfade();
    TabLook tabLook_;
    juce::MenuBarComponent menuBar_ { this };
    DesktopController controller_;
    ShortcutSettings shortcuts_;
    Timeline timeline_;
    std::unique_ptr<ControlCommands> controlCommands_;
    std::unique_ptr<ControlServer> controlServer_, assistantControl_;
    juce::File assistantControlDirectory_;
    SourceControlPanel sourceControl_;
    juce::ApplicationProperties preferences_;
    std::unique_ptr<BrowserPanel> browser_;
    std::unique_ptr<juce::Component> emptyProject_;
    ReviewsView reviews_;
    ActivityBar activity_;
    StatusBar statusBar_;
    juce::Component sidebarContent_, assistantContent_;
    ResizeHandle sidebarHandle_ { true }, detailHandle_ { false }, assistantHandle_ { true };
    juce::Label assistantTitle_;
    IconButton closeAssistant_ { Icon::close, juce::String::fromUTF8("AI 패널 닫기") };
    juce::TextButton assistantButton_ { juce::String::fromUTF8("AI 채팅") };
    std::unique_ptr<juce::Component> assistant_;
    project::Id assistantGeneration_;
    juce::TooltipWindow tooltips_ { this, 800 };
    SidebarView sidebarView_ = SidebarView::browser, lastSidebarView_ = SidebarView::browser;
    int sidebarWidth_ = minimumSidebarWidth, detailHeight_ = 260, assistantWidth_ = 360;
    int lastDetailHeight_ = 260, lastAssistantWidth_ = 360;
    int sidebarDragOrigin_ = 0, sidebarRestoreWidth_ = minimumSidebarWidth;
    int detailDragOrigin_ = 0, assistantDragOrigin_ = 0;
    juce::File loadedVersionFolder_;
    juce::String remoteLinkRequested_;
    std::string remoteCountsKey_;
    int branchPickerStage_ = 0;
    bool showChangeMarks_ = true, changeMarksVisible_ = true;
    std::uint64_t shownChangeMarks_ = std::numeric_limits<std::uint64_t>::max();
    juce::Viewport viewport_, toolViewport_;
    std::unique_ptr<CompareEditor> compare_;
    bool showingCompare_ = false;
    juce::TextButton arrangementTab_ { juce::String::fromUTF8("편곡") }, compareTab_;
    IconButton closeCompare_ { Icon::close, juce::String::fromUTF8("비교 닫기") };
    std::unique_ptr<juce::Component> tool_;
    juce::TextButton* activeTab_ = nullptr;
    juce::Label detailTitle_;
    IconButton closeTool_ { Icon::close, juce::String::fromUTF8("패널 닫기 (Esc)") };
    juce::TextButton clipTab_ { juce::String::fromUTF8("클립") };
    juce::TextButton* lastDetailTab_ = nullptr;
    bool detailDismissed_ = false;
    juce::StringArray recentProjects_;
    project::Id toolGeneration_;
    juce::String projectPreferencesKey_;
    bool recentProjectRegistered_ = false;
    juce::TextButton import_ { juce::String::fromUTF8("오디오 가져오기") }, save_ { juce::String::fromUTF8("저장") },
        undo_ { juce::String::fromUTF8("실행 취소") }, redo_ { juce::String::fromUTF8("다시 실행") }, demo_ { juce::String::fromUTF8("데모 열기") };
    ControlBar controlBar_ { controller_ };
    std::map<int, int> computerNotes_;
    std::set<project::Id> armedTracks_;
    project::Id inputGeneration_;
    juce::TextButton markers_ { juce::String::fromUTF8("마커") };
    juce::TextButton takes_ { juce::String::fromUTF8("테이크") };
    juce::Label projectTitle_;
    std::unique_ptr<juce::FileChooser> chooser_;
    std::unique_ptr<juce::FileChooser> saveChooser_;
    juce::TextButton input_ { juce::String::fromUTF8("입력·녹음") };

    juce::TextButton render_ { juce::String::fromUTF8("오디오 내보내기·청취") };
    juce::TextButton trackRender_ { juce::String::fromUTF8("트랙 고정·바운스") };
    juce::TextButton recovery_ { juce::String::fromUTF8("자동 저장·복구") };
    juce::TextButton plugins_ { juce::String::fromUTF8("장치") };
    juce::TextButton automation_ { juce::String::fromUTF8("자동화") };
    juce::TextButton routing_ { juce::String::fromUTF8("라우팅") };
    juce::TextButton piano_ { juce::String::fromUTF8("피아노롤") };
    juce::TextButton midi_ { juce::String::fromUTF8("미디·악기") }, mixer_ { juce::String::fromUTF8("믹서") };
};

}
