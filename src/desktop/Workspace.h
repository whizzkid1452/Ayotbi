#pragma once

#include "BrowserPanel.h"
#include "GridSelector.h"
#include "ShellParts.h"
#include "Timeline.h"
#include "SourceControlPanel.h"
#include "TransportButton.h"

namespace ayotbi::desktop {

// The single main window. Fixed regions: menu bar, transport, activity bar and sidebar on the left,
// the arrangement in the centre with a resizable detail area under it, and a status bar along the bottom.
class Workspace final : public juce::Component, public juce::FileDragAndDropTarget, public juce::MenuBarModel,
    private juce::Timer {
public:
    static constexpr int defaultWidth = 1460;
    static constexpr int defaultHeight = 760;

    explicit Workspace(juce::File folder, bool demo = false);
    ~Workspace() override;
    void paint(juce::Graphics&) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress&) override;
    bool isInterestedInFileDrag(const juce::StringArray&) override { return true; }
    void filesDropped(const juce::StringArray&, int, int) override;
    [[nodiscard]] bool canClose() const { return !controller_.busy() && !controller_.inputActive() && !controller_.hasPendingMidiBackup() && controller_.canCloseWithoutSaving(); }
    void save() { controller_.save(); }
    [[nodiscard]] DesktopController& controller() { return controller_; }
    void showSidebar(SidebarView);
    [[nodiscard]] SidebarView sidebarView() const { return sidebarView_; }
    juce::StringArray getMenuBarNames() override;
    juce::PopupMenu getMenuForIndex(int, const juce::String&) override;
    void menuItemSelected(int, int) override {}

private:
    void timerCallback() override;
    void refresh();
    void refreshProjectPreferences();
    void storeProjectPreferences();
    void storeLayoutPreferences();
    void refreshSourceControlStatus();
    void showStatus(const juce::String&);

    void refreshClipInspector();
    void refreshDockVisibility();
    void layoutMenuBar(juce::Rectangle<int>);
    void layoutTransport(juce::Rectangle<int>);
    void layoutDock(juce::Rectangle<int>&);
    void showTool(std::unique_ptr<juce::Component>, juce::TextButton* tab = nullptr, juce::String title = {});
    void closeTool();
    void chooseOpenProject();
    void selectInputTrack(const project::Id&, bool monitor);
    void toggleRecord();
    void openProject(const juce::File&);
    void applyFades();
    void applyClipGain();
    void applyCrossfade();
    juce::MenuBarComponent menuBar_ { this };
    DesktopController controller_;
    Timeline timeline_;
    SourceControlPanel sourceControl_;
    juce::ApplicationProperties preferences_;
    std::unique_ptr<BrowserPanel> browser_;
    ReviewsView reviews_;
    ActivityBar activity_;
    StatusBar statusBar_;
    ResizeHandle sidebarHandle_ { true }, detailHandle_ { false };
    juce::TooltipWindow tooltips_ { this, 800 };
    SidebarView sidebarView_ = SidebarView::browser, lastSidebarView_ = SidebarView::browser;
    int sidebarWidth_ = 280, detailHeight_ = 300, dragOrigin_ = 0;
    juce::File loadedVersionFolder_;
    juce::Viewport viewport_, toolViewport_;
    std::unique_ptr<juce::Component> tool_;
    juce::TextButton* activeTab_ = nullptr;
    juce::Label detailTitle_;
    IconButton closeTool_ { Icon::close, juce::String::fromUTF8("패널 닫기 (Esc)") };
    bool choosingClip_ = false;
    juce::TextButton clipTab_ { juce::String::fromUTF8("클립") };
    juce::StringArray recentProjects_;
    project::Id toolGeneration_;
    juce::String projectPreferencesKey_;
    bool recentProjectRegistered_ = false;
    juce::TextButton import_ { juce::String::fromUTF8("오디오 가져오기") }, save_ { juce::String::fromUTF8("저장") },
        undo_ { juce::String::fromUTF8("실행 취소") }, redo_ { juce::String::fromUTF8("다시 실행") }, demo_ { juce::String::fromUTF8("데모 열기") };
    TransportButton play_ { TransportButton::Icon::play }, stop_ { TransportButton::Icon::stop },
        record_ { TransportButton::Icon::record }, click_ { TransportButton::Icon::metronome };
    MetronomeMode enabledClickMode_ = MetronomeMode::playbackAndRecording;
    project::Id armedTrack_;
    project::Id inputGeneration_;
    juce::TextButton markers_ { juce::String::fromUTF8("마커") };
    juce::TextButton takes_ { juce::String::fromUTF8("테이크") };
    GridSelector grid_ { controller_ };
    juce::Label projectTitle_;
    juce::Label clipInfo_, fadeInLabel_, fadeOutLabel_, clipGainLabel_;
    juce::ComboBox clipSelector_;
    std::vector<project::Id> clipOptions_;
    juce::TextEditor fadeIn_, fadeOut_, clipGain_;
    juce::TextButton split_ { juce::String::fromUTF8("재생 위치에서 분할") },
        fades_ { juce::String::fromUTF8("페이드 적용") }, erase_ { juce::String::fromUTF8("클립 삭제") };
    juce::TextButton setClipGain_ { juce::String::fromUTF8("게인 적용") },
        crossfade_ { juce::String::fromUTF8("크로스페이드") };
    std::optional<project::AudioClip> shownClip_;
    project::Id shownId_;
    std::unique_ptr<juce::FileChooser> chooser_;
    juce::TextButton input_ { juce::String::fromUTF8("입력·녹음") };

    juce::TextButton render_ { juce::String::fromUTF8("WAV 내보내기·청취") };
    juce::TextButton recovery_ { juce::String::fromUTF8("자동 저장·복구") };
    juce::TextButton plugins_ { juce::String::fromUTF8("장치") };
    juce::TextButton automation_ { juce::String::fromUTF8("자동화") };
    juce::TextButton routing_ { juce::String::fromUTF8("라우팅") };
    juce::TextButton piano_ { juce::String::fromUTF8("피아노롤") };
    juce::TextButton midi_ { juce::String::fromUTF8("미디·악기") }, mixer_ { juce::String::fromUTF8("믹서") };
};

}
