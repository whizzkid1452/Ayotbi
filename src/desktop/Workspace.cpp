#include "Workspace.h"

#include "ControlCommands.h"
#include "AssistantPanel.h"
#include "AssistantDiagnostics.h"
#include "ControlServer.h"
#include "collaboration/NativeAccount.h"
#include "CollaborationPanel.h"
#include "WorkspaceColours.h"
#include "BrandWordmark.h"
#include "AudioInputPanel.h"
#include "InputPanel.h"
#include "MidiInputPanel.h"
#include "PianoRollPanel.h"
#include "PluginLatencyPanel.h"
#include "AutomationPanel.h"
#include "RoutingPanel.h"
#include "MixerPanel.h"
#include "MarkerPanel.h"
#include "MeterMenu.h"
#include "TakePanel.h"
#include "RecoveryPanel.h"
#include "MediaRepairPanel.h"
#include "RenderPanel.h"
#include "ClipDetail.h"
#include "VersionReviewPanel.h"
#include "QuickPick.h"
#include "BranchPanel.h"
#include "GitOutputPanel.h"
#include "RemoteSyncPanel.h"
#include "ReviewListPanel.h"
#include "GitHubReviews.h"
#include "project/TrackFolderEdit.h"

#include <ayotbi/BuildInfo.h>
#include <cmath>

namespace ayotbi::desktop {
namespace {

using namespace workspaceColours;

juce::String tr(const char* value) { return juce::String::fromUTF8(value); }

constexpr int menuBarHeight = 37;
constexpr int brandWidth = 66;
constexpr int brandGap = 12;
constexpr int menuInset = 8;
constexpr int transportHeight = 64;
constexpr int transportActionsWidth = 220;
constexpr int fullTransportWidth = 1100 + transportActionsWidth;
constexpr int minimumArrangementWidth = 480;
constexpr int minimumArrangementHeight = 200;
constexpr int dockHeaderHeight = 38;
constexpr int minimumAssistantContentWidth = 320;
constexpr int collapseThreshold = 6;

class EmptyProject final : public juce::Component {
public:
    EmptyProject(std::function<void()> importAudio, std::function<void()> addMidi)
    {
        setInterceptsMouseClicks(false, true);
        for (auto* label : { &title_, &description_ }) {
            addAndMakeVisible(label);
            label->setInterceptsMouseClicks(false, false);
            label->setJustificationType(juce::Justification::centred);
        }
        title_.setText(tr("첫 트랙을 추가하세요"), juce::dontSendNotification);
        title_.setFont(strongFont(22.0f));
        description_.setText(tr("오디오 파일을 타임라인으로 드래그하거나 MIDI 트랙을 추가하세요."), juce::dontSendNotification);
        description_.setColour(juce::Label::textColourId, secondary);
        addAndMakeVisible(import_);
        import_.setColour(juce::TextButton::buttonColourId, accent);
        import_.setColour(juce::TextButton::textColourOffId, accentText);
        addAndMakeVisible(midi_);
        import_.onClick = std::move(importAudio);
        midi_.onClick = std::move(addMidi);
    }

    void resized() override
    {
        auto area = getLocalBounds().withSizeKeepingCentre(getWidth(), 106);
        title_.setBounds(area.removeFromTop(32));
        description_.setBounds(area.removeFromTop(26));
        area.removeFromTop(12);
        auto buttons = area.withSizeKeepingCentre(252, 32);
        import_.setBounds(buttons.removeFromLeft(132));
        buttons.removeFromLeft(8);
        midi_.setBounds(buttons);
    }

private:
    juce::Label title_, description_;
    juce::TextButton import_ { tr("오디오 가져오기") }, midi_ { tr("MIDI 트랙 추가") };
};

}

Workspace::Workspace(juce::File folder, bool demo, bool isolated)
    : controller_(folder, isolated ? folder.getChildFile(".local/pluginCatalogue.xml") : juce::File {}),
      timeline_(controller_, shortcuts_), sourceControl_(controller_)
{
    setWantsKeyboardFocus(true);
    addAndMakeVisible(menuBar_);
    juce::PropertiesFile::Options preferences;
    preferences.applicationName = "Ayotbi";
    preferences.filenameSuffix = "settings";
    preferences.folderName = settingsFolder;
    preferences.osxLibrarySubFolder = "Application Support";
    preferences_.setStorageParameters(preferences);
    auto* settings = preferences_.getUserSettings();
    shortcuts_.load(*settings);
    controlBar_.showShortcutHints(shortcuts_);
    recentProjects_.addLines(settings->getValue("recentProjects"));
    sidebarWidth_ = juce::jlimit(1, 480, settings->getIntValue("sidebarWidth", sidebarWidth_));
    detailHeight_ = lastDetailHeight_ = juce::jmax(140, settings->getIntValue("detailHeight", detailHeight_));
    assistantWidth_ = lastAssistantWidth_ = juce::jlimit(320, 640, settings->getIntValue("assistantWidth", assistantWidth_));
    const auto storedView = settings->getIntValue("sidebarView", static_cast<int>(SidebarView::browser));
    sidebarView_ = storedView >= 0 && storedView <= static_cast<int>(SidebarView::reviews)
        ? static_cast<SidebarView>(storedView) : SidebarView::browser;
    if (sidebarView_ != SidebarView::none) lastSidebarView_ = sidebarView_;

    browser_ = std::make_unique<BrowserPanel>(controller_, *settings);
    browser_->targetTrack = [this] { return timeline_.selectedTrack(); };
    addAndMakeVisible(sidebarContent_);
    sidebarContent_.setComponentID("workspace-sidebar");
    sidebarContent_.addChildComponent(*browser_);
    sidebarContent_.addChildComponent(sourceControl_);
    sidebarContent_.addChildComponent(reviews_);
    sourceControl_.onOpenPanel = [this](std::unique_ptr<juce::Component> panel, juce::String title) { showTool(std::move(panel), nullptr, title); };
    sourceControl_.onReveal = [this](const project::MusicObject& object) { revealObject(object); };
    sourceControl_.onCompare = [this](const project::MusicObject& object) { openCompare(object, true); };
    sourceControl_.onShowComparison = [this] { openCompare(std::nullopt, false); };
    for (auto* tab : { &arrangementTab_, &compareTab_ }) {
        addChildComponent(tab);
        tab->setLookAndFeel(&tabLook_);
        tab->setRadioGroupId(4102);
    }
    addChildComponent(closeCompare_);
    arrangementTab_.onClick = [this] { showEditor(false); };
    compareTab_.onClick = [this] { showEditor(true); };
    closeCompare_.onClick = [this] { closeCompare(); };
    reviews_.onProductReviews = [this] { showTool(createReviewListPanel(controller_), nullptr, tr("제품 PR")); };
    reviews_.onGitHubReviews = [this] { showTool(createGitHubReviewsPanel(controller_), nullptr, tr("GitHub PR")); };
    addAndMakeVisible(activity_);
    activity_.onSelect = [this](SidebarView view) { showSidebar(sidebarView_ == view ? SidebarView::none : view); };
    addAndMakeVisible(statusBar_);
    statusBar_.onBranch = [this] { requestBranchPicker(); };
    sourceControl_.onBranchPicker = [this] { requestBranchPicker(); };
    sourceControl_.onCommandPalette = [this] { openCommandPalette(); };
    sourceControl_.onBranchFrom = [this](const std::string& commit, const juce::String& label) { askBranchName(commit, label); };
    const auto openRemote = [this] { showTool(createRemoteSyncPanel(controller_), nullptr, tr("원격")); };
    sourceControl_.onSync = [this, openRemote] { if (controller_.remoteLink()) controller_.syncRemote(); else openRemote(); };
    sourceControl_.onPush = [this, openRemote] { if (controller_.remoteLink()) controller_.pushCurrentBranch(); else openRemote(); };
    sourceControl_.onFetch = [this, openRemote] {
        if (const auto& link = controller_.remoteLink(); link && controller_.remoteTracksCurrentBranch())
            controller_.startRemoteTransfer(RemoteOperation::fetch, *link);
        else openRemote();
    };
    sourceControl_.onPull = [this, openRemote] { if (controller_.remoteTracksCurrentBranch()) controller_.pullCurrentBranch(); else openRemote(); };
    sourceControl_.onPublish = [this, openRemote] { if (controller_.remoteLink()) controller_.publishCurrentBranch(); else openRemote(); };
    sourceControl_.onShowOutput = [this] { showTool(createGitOutputPanel(controller_), nullptr, tr("Git 출력")); };
    statusBar_.onSync = sourceControl_.onSync;
    addAndMakeVisible(sidebarHandle_);
    sidebarHandle_.setComponentID("resize-sidebar");
    sidebarHandle_.onDragStart = [this] {
        sidebarDragOrigin_ = sidebarContent_.getWidth();
        sidebarRestoreWidth_ = juce::jmax(minimumSidebarWidth, sidebarWidth_);
    };
    sidebarHandle_.onDrag = [this](int delta) {
        const auto maximum = juce::jlimit(0, 480, getWidth() - ActivityBar::width - minimumArrangementWidth - assistantContent_.getWidth());
        const auto candidate = juce::jlimit(0, maximum, sidebarDragOrigin_ + delta);
        const auto width = candidate <= collapseThreshold ? 0 : candidate;
        if (sidebarView_ == SidebarView::none && width == 0) return;
        sidebarWidth_ = width;
        if (sidebarView_ == SidebarView::none) showSidebar(lastSidebarView_);
        else { resized(); repaint(); }
    };
    sidebarHandle_.onDragEnd = [this] {
        if (sidebarWidth_ == 0) {
            sidebarWidth_ = sidebarRestoreWidth_;
            showSidebar(SidebarView::none);
        }
        storeLayoutPreferences();
    };
    addChildComponent(detailHandle_);
    detailHandle_.setComponentID("resize-detail");
    detailHandle_.onDragStart = [this] {
        detailDragOrigin_ = detailHeight_ < dockHeaderHeight ? detailHeight_ : toolViewport_.getHeight() + dockHeaderHeight;
    };
    detailHandle_.onDrag = [this](int delta) {
        const auto maximum = juce::jmax(0, getHeight() - menuBarHeight - transportHeight - StatusBar::height - minimumArrangementHeight);
        const auto candidate = juce::jlimit(0, maximum, detailDragOrigin_ - delta);
        detailHeight_ = candidate <= collapseThreshold ? 0 : candidate;
        resized(); repaint();
    };
    detailHandle_.onDragEnd = [this] {
        if (detailHeight_ >= 140) lastDetailHeight_ = detailHeight_;
        if (detailHeight_ == 0) timeline_.grabKeyboardFocus();
        storeLayoutPreferences();
    };

    addChildComponent(assistantContent_);
    assistantContent_.setComponentID("workspace-assistant");
    assistantContent_.addAndMakeVisible(assistantTitle_);
    assistantTitle_.setText(tr("AI 채팅"), juce::dontSendNotification);
    assistantTitle_.setFont(strongFont(captionSize));
    assistantTitle_.setColour(juce::Label::textColourId, secondary);
    assistantContent_.addAndMakeVisible(closeAssistant_);
    closeAssistant_.onClick = [this] { closeAssistant(); };
    addAndMakeVisible(assistantButton_);
    assistantButton_.setComponentID("toggle-assistant");
    assistantButton_.setTooltip(tr("AI 채팅 열기·닫기"));
    assistantButton_.onClick = [this] {
        if (assistant_ && assistantWidth_ > 0) closeAssistant();
        else showAssistant();
    };
    addChildComponent(assistantHandle_);
    assistantHandle_.setComponentID("resize-assistant");
    assistantHandle_.onDragStart = [this] { assistantDragOrigin_ = assistantContent_.getWidth(); };
    assistantHandle_.onDrag = [this](int delta) {
        const auto maximum = juce::jlimit(0, 640, getWidth() - ActivityBar::width - minimumArrangementWidth - sidebarContent_.getWidth());
        const auto candidate = juce::jlimit(0, maximum, assistantDragOrigin_ - delta);
        assistantWidth_ = candidate <= collapseThreshold ? 0 : candidate;
        resized(); repaint();
    };
    assistantHandle_.onDragEnd = [this] {
        if (assistantWidth_ >= 320) lastAssistantWidth_ = assistantWidth_;
        if (assistantWidth_ == 0) timeline_.grabKeyboardFocus();
        storeLayoutPreferences();
    };
    addChildComponent(detailTitle_);
    detailTitle_.setFont(strongFont(captionSize));
    detailTitle_.setColour(juce::Label::textColourId, secondary);

    const auto bindTool = [this](juce::TextButton& button, auto create) {
        button.onClick = [this, &button, create] {
            const bool tab = isDetailTab(&button);
            if (activeTab_ == &button) {
                if (detailHeight_ < dockHeaderHeight) restoreDetailHeight();
                else if (!tab) closeTool();
                return;
            }
            detailDismissed_ = false;
            showTool(create(), &button);
        };
    };

    const TrackSelection trackSelection { [this] { return timeline_.selectedTrack(); },
        [this](project::Id id) { timeline_.selectTrack(std::move(id)); } };
    bindTool(input_, [this, trackSelection] {
        return createAudioInputPanel(controller_, trackSelection,
            [this] { return armedAudioTracks(); }, [this] { return armedMidiTrack(); });
    });
    bindTool(mixer_, [this, trackSelection] {
        return createMixerPanel(controller_, trackSelection, [this] { routing_.onClick(); });
    });
    bindTool(plugins_, [this, trackSelection] { return createPluginLatencyPanel(controller_, trackSelection); });
    bindTool(automation_, [this] {
        return createAutomationPanel(controller_, [this](project::Id lane) {
            timeline_.showAutomationLane(std::move(lane));
            refreshTimeline();
        }, shortcuts_);
    });
    bindTool(routing_, [this, trackSelection] { return createRoutingPanel(controller_, trackSelection); });
    bindTool(midi_, [this, trackSelection] { return createMidiInputPanel(controller_, trackSelection, shortcuts_); });
    bindTool(piano_, [this] { return createPianoRollPanel(controller_, timeline_.selectedClip(), {}, shortcuts_); });
    bindTool(markers_, [this] { return createMarkerPanel(controller_); });
    bindTool(takes_, [this] { return createTakePanel(controller_, timeline_); });
    bindTool(render_, [this] { return createRenderPanel(controller_); });
    bindTool(trackRender_, [this, trackSelection] {
        return createTrackRenderPanel(controller_, trackSelection, [this](project::Id clip) {
            timeline_.selectClip(std::move(clip));
            openDetail(DetailTab::clip);
        });
    });
    bindTool(recovery_, [this] { return createRecoveryPanel(controller_); });
    bindTool(clipTab_, [this] { return std::make_unique<ClipDetail>(controller_, timeline_); });
    for (auto* tab : { &clipTab_, &plugins_, &mixer_, &automation_ }) {
        addChildComponent(tab);
        tab->setRadioGroupId(4101);
        tab->setClickingTogglesState(false);
        tab->setLookAndFeel(&tabLook_);
    }
    clipTab_.setTooltip(tr("클립 · 선택한 클립의 게인·페이드 또는 피아노롤"));
    plugins_.setTooltip(tr("장치 · 선택한 트랙의 플러그인 체인과 지연"));
    mixer_.setTooltip(tr("믹서 · 트랙별 볼륨·팬·음소거·솔로와 레벨"));
    automation_.setTooltip(tr("자동화 · 오토메이션 레인 편집과 기록"));

    addChildComponent(toolViewport_);
    toolViewport_.setComponentID("workspace-detail");
    toolViewport_.setScrollBarsShown(true, true);
    addChildComponent(closeTool_);
    closeTool_.onClick = [this] { detailDismissed_ = true; closeTool(); timeline_.grabKeyboardFocus(); };
    addAndMakeVisible(controlBar_);
    controlBar_.onRecord = [this] { toggleRecord(); };
    controlBar_.onComputerKeysChanged = [this](bool enabled) {
        if (enabled) timeline_.grabKeyboardFocus();
        else releaseComputerKeys();
    };
    timeline_.onPerformanceKey = [this](const juce::KeyPress& key) { return playComputerKey(key); };
    controlBar_.onStatus = [this](const juce::String& message) { showStatus(message); };
    import_.onClick = [this] { browser_->chooseAudio(); };
    save_.onClick = [this] { save(); };
    undo_.onClick = [this] { controller_.execute(project::Undo {}); };
    redo_.onClick = [this] { controller_.execute(project::Redo {}); };
    demo_.onClick = [this] { controller_.createDemo(); };
    addAndMakeVisible(viewport_); viewport_.setViewedComponent(&timeline_, false);
    viewport_.setComponentID("workspace-arrangement");
    viewport_.setScrollBarsShown(true, true);
    emptyProject_ = std::make_unique<EmptyProject>([this] { browser_->chooseAudio(); }, [this] { controller_.addMidiTrack(); });
    viewport_.addChildComponent(*emptyProject_);
    viewport_.setScrollOnDragMode(juce::Viewport::ScrollOnDragMode::never);
    timeline_.onMidiEdit = [this](project::Id id) {
        timeline_.selectClip(std::move(id));
        showDetail(clipTab_);
        if (auto* clip = dynamic_cast<ClipDetail*>(tool_.get())) clip->focusEditor();
    };
    timeline_.onTrackInput = [this](const project::Id& id, bool monitor) { selectInputTrack(id, monitor); };
    timeline_.onBounceTrack = [this] { bounceSelectedTrack(); };
    timeline_.onDropStatus = [this](const auto& message) { showStatus(message); };
    timeline_.onMidiTrackEdit = [this](const auto& id) {
        timeline_.selectTrack(id);
        if (midi_.onClick) midi_.onClick();
    };
    timeline_.onTrackHeightsChanged = [this] { storeProjectPreferences(); };
    timeline_.onSoundDropped = [this](const juce::File& file) { browser_->noteImported(file); };
    timeline_.onZoomChanged = [this] { storeProjectPreferences(); };
    timeline_.onSelection = [this] {
        if (!timeline_.selectedClips().empty() && activeTab_ != &clipTab_ && (tool_ == nullptr ? !detailDismissed_ : detailHeight_ > 0 && isDetailTab(activeTab_)))
            showDetail(clipTab_);
        else if (auto* clip = dynamic_cast<ClipDetail*>(tool_.get())) clip->refresh();
    };
    for (auto* button : { &save_, &undo_, &redo_ })
        addAndMakeVisible(button);
    addAndMakeVisible(projectTitle_);
    projectTitle_.setFont(strongFont(labelSize));
    projectTitle_.setJustificationType(juce::Justification::centredLeft);
    projectTitle_.setMinimumHorizontalScale(0.8f);
    projectTitle_.setColour(juce::Label::textColourId, text);
    controller_.onChange = [this] { refresh(); };
    controller_.onChooseSaveLocation = [this](DesktopController::SaveCompletion completion) {
        chooseSaveDestination(false, std::move(completion));
    };
    controller_.onProjectSavedAs = [this] {
        const auto path = controller_.folder().getFullPathName();
        const auto source = controller_.snapshot();
        const auto id = juce::String(source.project->id);
        projectPreferencesKey_ = "projectUi." + juce::URL::addEscapeChars(path + "\n" + id, true);
        recentProjectRegistered_ = false;
        if (activeTab_ == &render_) toolGeneration_ = source.generation;
    };
    controller_.onTakesCommitted = [this](const std::vector<RecordedTakeSelection>& takes) {
        if (takes.empty()) return;
        const auto selected = std::ranges::find(takes, timeline_.selectedTrack(), &RecordedTakeSelection::track);
        const auto& take = selected == takes.end() ? takes.front() : *selected;
        if (take.group) {
            timeline_.selectTrack(take.track);
            showTool(createTakePanel(controller_, timeline_, *take.group, take.take), &takes_);
        } else {
            timeline_.selectClip(take.take);
            openDetail(DetailTab::clip);
        }
    };
    controller_.onMissingMedia = [this] { showMissingMedia(); };
    controller_.onMissingPlugins = [this](const project::Project& song, const project::MissingPluginImpact& impact) {
        juce::StringArray lines;
        for (const auto& [id, owner] : impact.ownerByInstance) {
            juce::StringArray affected;
            for (const auto& track : song.trackOrder) {
                const auto dependencies = impact.signalsByTrack.find(track);
                if (dependencies != impact.signalsByTrack.end() && dependencies->second.contains(id))
                    affected.add(juce::String::fromUTF8(song.tracks.at(track).name.c_str()));
            }
            if (impact.masterSignal.contains(id)) affected.add(tr("마스터"));
            lines.add(juce::String::fromUTF8(song.tracks.at(owner).name.c_str()) + tr(" · ") + juce::String::fromUTF8(song.plugins.at(id).identifier.c_str()));
            lines.add(tr("인스턴스 ID  ") + juce::String::fromUTF8(id.c_str()));
            lines.add(affected.isEmpty() ? tr("현재 신호에서 사용하지 않음") : tr("영향받는 신호 (솔로 해제 기준)  ") + affected.joinIntoString(", "));
            lines.add({});
        }

        auto report = std::make_unique<juce::TextEditor>();
        report->setMultiLine(true);
        report->setReadOnly(true);
        report->setScrollbarsShown(true);
        report->setTitle(tr("누락된 VST3와 영향받는 트랙"));
        report->setText(lines.joinIntoString("\n"), false);
        report->getProperties().set("detailFlexible", true);
        showTool(std::move(report), nullptr, tr("누락된 VST3"));
    };
    activity_.setActive(sidebarView_);
    browser_->setVisible(sidebarView_ == SidebarView::browser);
    sourceControl_.setVisible(sidebarView_ == SidebarView::sourceControl);
    reviews_.setVisible(sidebarView_ == SidebarView::reviews);
    setSize(defaultWidth, defaultHeight);
    refresh();
    startTimerHz(30);
    if (controller_.folder().getChildFile("project.json").existsAsFile()) controller_.open(controller_.folder());
    else if (demo) controller_.createDemo();
}

void Workspace::startControl()
{
    if (controlServer_) return;

    if (!controlCommands_) controlCommands_ = std::make_unique<ControlCommands>(controller_, timeline_);
    controlServer_ = std::make_unique<ControlServer>([safe = juce::Component::SafePointer(this)](
        std::string_view method, const control::Json& params) {
        if (!safe || !safe->controlCommands_)
            return control::Json { { "ok", false }, { "code", "app_closing" } };

        return safe->controlCommands_->dispatch(method, params);
    });
}

Workspace::~Workspace()
{
    assistant_.reset();
    assistantControl_.reset();
    if (assistantControlDirectory_ != juce::File()) assistantControlDirectory_.deleteFile();
    controlServer_.reset();
    controlCommands_.reset();
    stopTimer();
    releaseComputerKeys();
    controller_.onChange = {};
    controller_.onChooseSaveLocation = {};
    controller_.onProjectSavedAs = {};
    controller_.onTakesCommitted = {};
    controller_.onMissingMedia = {};
    controller_.onMissingPlugins = {};
    toolViewport_.setViewedComponent(nullptr, false);
    viewport_.setViewedComponent(nullptr, false);
}

void Workspace::showSidebar(SidebarView view)
{
    if (view == sidebarView_) return;

    sidebarView_ = view;
    if (view != SidebarView::none) lastSidebarView_ = view;
    activity_.setActive(view);
    browser_->setVisible(view == SidebarView::browser);
    sourceControl_.setVisible(view == SidebarView::sourceControl);
    reviews_.setVisible(view == SidebarView::reviews);
    if (view == SidebarView::sourceControl && controller_.folder().getChildFile(".git").exists()
        && !controller_.busy() && !controller_.inputActive() && !controller_.editingLocked())
        controller_.refreshVersions();
    storeLayoutPreferences();
    resized();
    repaint();
}

void Workspace::storeLayoutPreferences()
{
    auto* settings = preferences_.getUserSettings();
    settings->setValue("sidebarWidth", sidebarWidth_ > 0 ? sidebarWidth_ : sidebarRestoreWidth_);
    settings->setValue("detailHeight", detailHeight_ >= 140 ? detailHeight_ : lastDetailHeight_);
    settings->setValue("assistantWidth", assistantWidth_ >= 320 ? assistantWidth_ : lastAssistantWidth_);
    settings->setValue("sidebarView", static_cast<int>(sidebarView_));
}

void Workspace::showStatus(const juce::String& message)
{
    statusBar_.setStatus(message);
}

void Workspace::showTool(std::unique_ptr<juce::Component> component, juce::TextButton* tab, juce::String title)
{
    if (activeTab_ == &automation_ && tab != &automation_) {
        timeline_.showAutomationLane({});
        refreshTimeline();
    }
    toolViewport_.setViewedComponent(nullptr, false);

    activeTab_ = tab;
    if (isDetailTab(tab)) lastDetailTab_ = tab;

    if (detailHeight_ < dockHeaderHeight) detailHeight_ = lastDetailHeight_;
    tool_ = std::move(component);
    toolGeneration_ = controller_.snapshot().generation;
    toolViewport_.setViewedComponent(tool_.get(), false);
    toolViewport_.setViewPosition(0, 0);
    toolViewport_.setVisible(true);
    closeTool_.setVisible(true);
    detailHandle_.setVisible(true);
    detailTitle_.setVisible(true);
    detailTitle_.setText(isDetailTab(tab) ? juce::String() : (tab != nullptr ? tab->getButtonText() : title), juce::dontSendNotification);
    for (auto* detailTab : { &clipTab_, &plugins_, &mixer_, &automation_ }) {
        detailTab->setVisible(true);
        detailTab->setToggleState(detailTab == tab, juce::dontSendNotification);
    }
    resized();
    repaint();
}

void Workspace::closeTool()
{
    if (activeTab_ == &render_) controller_.stopPreview();
    if (activeTab_ == &automation_) {
        timeline_.showAutomationLane({});
        refreshTimeline();
    }
    toolViewport_.setViewedComponent(nullptr, false);
    tool_.reset();
    if (detailHeight_ < dockHeaderHeight) detailHeight_ = lastDetailHeight_;

    activeTab_ = nullptr;
    toolViewport_.setVisible(false);
    closeTool_.setVisible(false);
    detailHandle_.setVisible(false);
    detailTitle_.setVisible(false);
    for (auto* detailTab : { &clipTab_, &plugins_, &mixer_, &automation_ }) detailTab->setVisible(false);
    resized();
    repaint();
}

void Workspace::storeProjectPreferences()
{
    if (projectPreferencesKey_.isEmpty() || !controller_.storedDocumentHash()) return;

    const auto transport = controller_.transportSettings();
    juce::DynamicObject::Ptr data = new juce::DynamicObject;
    data->setProperty("schema", 1);
    data->setProperty("zoom", timeline_.zoom());
    data->setProperty("grid", static_cast<int>(transport.grid));
    data->setProperty("metronome", static_cast<int>(transport.metronome));
    data->setProperty("countIn", static_cast<int>(transport.countIn));
    if (transport.loop) {
        data->setProperty("loopBegin", juce::var(static_cast<juce::int64>(transport.loop->begin.value)));
        data->setProperty("loopEnd", juce::var(static_cast<juce::int64>(transport.loop->end.value)));
        data->setProperty("loopEnabled", transport.loop->enabled);
        data->setProperty("punch", transport.punch);
    }
    juce::DynamicObject::Ptr heights = new juce::DynamicObject;
    for (const auto& [id, height] : timeline_.trackHeights()) heights->setProperty(juce::Identifier(juce::String(id)), height);
    data->setProperty("trackHeights", juce::var(heights.get()));

    preferences_.getUserSettings()->setValue(projectPreferencesKey_, juce::JSON::toString(juce::var(data.get()), true));
}

void Workspace::refreshProjectPreferences()
{
    if (controller_.renderListening()) {
        projectPreferencesKey_.clear();
        return;
    }

    const auto path = controller_.folder().getFullPathName();
    const auto id = juce::String(controller_.snapshot().project->id);
    const auto key = "projectUi." + juce::URL::addEscapeChars(path + "\n" + id, true);
    auto* settings = preferences_.getUserSettings();
    if (projectPreferencesKey_ != key) {
        projectPreferencesKey_ = key;
        recentProjectRegistered_ = false;
        TransportSettings transport;
        double zoom = 90.0;
        const auto saved = juce::JSON::parse(settings->getValue(key));
        if (static_cast<int>(saved.getProperty("schema", 0)) == 1) {
            const auto readChoice = [&](const char* name, auto fallback, auto last) {
                const int value = static_cast<int>(saved.getProperty(name, static_cast<int>(fallback)));
                return value >= 1 && value <= static_cast<int>(last) ? static_cast<decltype(fallback)>(value) : fallback;
            };
            transport.grid = readChoice("grid", transport.grid, project::GridDivision::adaptive);
            transport.metronome = readChoice("metronome", transport.metronome, MetronomeMode::recordingOnly);
            transport.countIn = readChoice("countIn", transport.countIn, engine::RecordingCountIn::twoBars);
            const auto begin = static_cast<juce::int64>(saved.getProperty("loopBegin", -1));
            const auto end = static_cast<juce::int64>(saved.getProperty("loopEnd", -1));
            if (begin >= 0 && end > begin)
                transport.loop = PlaybackLoop { { begin }, { end }, static_cast<bool>(saved.getProperty("loopEnabled", false)) };
            transport.punch = static_cast<bool>(saved.getProperty("punch", false));
            zoom = static_cast<double>(saved.getProperty("zoom", zoom));
        }
        std::map<project::Id, int> heights;
        if (auto* stored = saved.getProperty("trackHeights", {}).getDynamicObject())
            for (const auto& property : stored->getProperties())
                if (property.value.isInt() || property.value.isDouble()) heights[property.name.toString().toStdString()] = static_cast<int>(property.value);
        timeline_.setTrackHeights(std::move(heights));

        controller_.restoreTransportSettings(transport);
        timeline_.setZoom(std::isfinite(zoom) ? zoom : 90.0);
        viewport_.setViewPosition(0, 0);
    }

    if (!recentProjectRegistered_ && controller_.storedDocumentHash()) {
        recentProjects_.removeString(path);
        recentProjects_.insert(0, path);
        while (recentProjects_.size() > 8) recentProjects_.remove(recentProjects_.size() - 1);
        settings->setValue("recentProjects", recentProjects_.joinIntoString("\n"));
        recentProjectRegistered_ = true;
    }
    storeProjectPreferences();
}

void Workspace::refresh()
{
    refreshProjectPreferences();

    if (tool_ && toolGeneration_ != controller_.snapshot().generation) {
        if (activeTab_ == &render_ && controller_.renderListening())
            showTool(createRenderPanel(controller_), &render_);
        else
            closeTool();
    }

    const auto source = controller_.snapshot();
    if (assistant_ && assistantGeneration_ != source.generation) {
        assistant_.reset();
        closeAssistant();
    }
    assistantProjectChanged(assistant_.get(), source.revision);

    const bool inputActive = controller_.inputActive();
    const bool editingLocked = inputActive || controller_.automationRecording() || controller_.editingLocked();
    const bool available = !controller_.busy() && !inputActive;
    import_.setEnabled(available && !editingLocked);
    save_.setEnabled(available && !editingLocked);
    for (auto* button : { &mixer_, &piano_, &plugins_, &automation_, &routing_, &render_, &trackRender_, &markers_, &takes_ })
        button->setEnabled(!editingLocked);
    undo_.setEnabled(controller_.canUndo() && !editingLocked);
    redo_.setEnabled(controller_.canRedo() && !editingLocked);
    timeline_.setEnabled(!editingLocked);
    controlBar_.refresh();
    if (inputGeneration_ != source.generation) {
        inputGeneration_ = source.generation;
        armedTracks_.clear();
    }
    std::erase_if(armedTracks_, [&](const auto& id) {
        const auto track = source.project->tracks.find(id);
        return track == source.project->tracks.end() || !track->second.enabled || track->second.frozen.has_value();
    });
    timeline_.setInputTracks(armedTracks_, controller_.monitoringTracks());

    const auto empty = source.project->tracks.empty();
    demo_.setEnabled(empty && available);
    emptyProject_->setVisible(empty && !controller_.missingMedia() && !controller_.renderListening());
    emptyProject_->setEnabled(available && !editingLocked);
    if (emptyProject_->isVisible()) emptyProject_->toFront(false);
    showStatus(controller_.status());
    controller_.refreshWorkingChanges();
    if (const auto& repository = controller_.versionRepository(); repository && repository->initialised && !controller_.versionAuthorLoaded())
        controller_.loadVersionAuthor();
    const auto projectName = juce::String::fromUTF8(source.project->name.c_str());
    juce::String state;
    if (controller_.renderListening()) state = tr("읽기 전용 청취");
    else if (controller_.recording()) state = tr("녹음 중");
    else if (!controller_.storedDocumentHash()) state = tr("첫 저장 전");
    else if (controller_.dirty()) state = tr("저장 전");
    else state = tr("저장됨");
    projectTitle_.setText(projectName + tr(" · ") + state, juce::dontSendNotification);
    projectTitle_.setTooltip(controller_.dirty() && !empty ? tr("저장하지 않은 편집이 있습니다.") : controller_.folder().getFullPathName());
    refreshSourceControlStatus();
    refreshTimeline();
    if (auto* clip = dynamic_cast<ClipDetail*>(tool_.get())) clip->refresh();
    repaint();
}

void Workspace::refreshTimeline()
{
    timeline_.refresh(viewport_.getMaximumVisibleWidth(), viewport_.getMaximumVisibleHeight());
    emptyProject_->setBounds(viewport_.getLocalBounds().withTrimmedLeft(Timeline::headerWidth).withTrimmedTop(timeline_.rulerHeight()));
}

void Workspace::timerCallback()
{
    controlBar_.tick();
    const auto* focused = juce::Component::getCurrentlyFocusedComponent();
    const auto* peer = getPeer();
    if (!controlBar_.computerKeysEnabled() || !peer || !peer->isFocused() || !focused || (focused != this && !isParentOf(focused))
        || dynamic_cast<const juce::TextEditor*>(focused) != nullptr) {
        releaseComputerKeys();
    } else {
        for (auto it = computerNotes_.begin(); it != computerNotes_.end();) {
            if (juce::KeyPress::isKeyCurrentlyDown(it->first)) { ++it; continue; }

            controller_.sendKeyboardNote(it->second, 0.0f, false, KeyboardSource::computer);
            it = computerNotes_.erase(it);
        }
    }
    timeline_.repaint();
    recovery_.setTooltip(controller_.recoveryStatus());

    const auto& repository = controller_.versionRepository();
    if (repository && repository->initialised && !controller_.remoteLinkLoaded() && !controller_.busy() && !controller_.inputActive()
        && !controller_.editingLocked() && remoteLinkRequested_ != controller_.folder().getFullPathName() + juce::String(controller_.snapshot().generation)) {
        remoteLinkRequested_ = controller_.folder().getFullPathName() + juce::String(controller_.snapshot().generation);
        controller_.loadRemoteConnection();
    }
    if (controller_.remoteTracksCurrentBranch() && repository->head) {
        const auto key = *repository->head + "|" + controller_.remoteLink()->branch;
        if (key != remoteCountsKey_) {
            remoteCountsKey_ = key;
            controller_.refreshRemoteCounts();
        }
    }

    const auto folder = controller_.folder();
    if (loadedVersionFolder_ != folder && !controller_.busy() && !controller_.inputActive() && !controller_.editingLocked()
        && folder.getChildFile("project.json").existsAsFile()) {
        loadedVersionFolder_ = folder;
        if (folder.getChildFile(".git").exists()) controller_.refreshVersions();
    }
    statusBar_.setRight(controller_.audioDeviceSummary());
    if (branchPickerStage_ == 1 && !controller_.busy()) {
        branchPickerStage_ = 2;
        controller_.refreshBranches();
    } else if (branchPickerStage_ == 2 && !controller_.busy()) {
        branchPickerStage_ = 0;
        openBranchPicker();
    }
    sourceControl_.refreshRows();
    if (shownChangeMarks_ != controller_.workingChangesRevision() || showChangeMarks_ != changeMarksVisible_) {
        shownChangeMarks_ = controller_.workingChangesRevision();
        changeMarksVisible_ = showChangeMarks_;
        Timeline::ChangeMarks marks;
        if (showChangeMarks_) {
            const auto source = controller_.snapshot();
            for (const auto& row : summariseChanges(controller_.workingChanges(), *source.project)) {
                using Kind = project::MusicObjectKind;
                const auto letter = row.letter;
                if (row.object.kind == Kind::track && letter != 'D') marks.tracks[row.object.id] = letter;
                if ((row.object.kind == Kind::audioClip || row.object.kind == Kind::midiClip) && letter != 'D') marks.clips[row.object.id] = letter;
                if (row.object.kind == Kind::pattern)
                    for (const auto& [id, clip] : source.project->midiClips)
                        if (clip.patternId == row.object.id) marks.clips.try_emplace(id, 'M');
                if ((row.object.kind == Kind::audioClip || row.object.kind == Kind::midiClip) && letter == 'D')
                    for (const auto& change : row.changes)
                        if (change.object == row.object && change.before.context && change.before.context->position
                            && !change.before.context->trackIds.empty()) {
                            marks.deleted.emplace_back(change.before.context->trackIds.front(), *change.before.context->position);
                            break;
                        }
            }
        }
        timeline_.setChangeMarks(std::move(marks));
    }
    const auto changes = sourceControl_.changeCount();
    activity_.setBadge(SidebarView::sourceControl, changes, changes == 0 && controller_.dirty() && controller_.versionRepository().has_value());
}

void Workspace::requestBranchPicker()
{
    const auto& repository = controller_.versionRepository();
    if (!repository || !repository->initialised) {
        showSidebar(SidebarView::sourceControl);
        return;
    }
    if (controller_.inputActive() || controller_.editingLocked()) {
        showStatus(tr("녹음·입력이나 진행 중인 작업을 마친 뒤 브랜치를 바꿔주세요."));
        return;
    }
    branchPickerStage_ = 1;
}

void Workspace::askBranchName(std::optional<std::string> commit, juce::String origin)
{
    const auto validate = [](const juce::String& name) -> juce::String {
        const auto branch = name.trim();
        if (branch.isEmpty()) return tr("브랜치 이름을 입력하세요.");
        if (branch.startsWithChar('-') || branch == "HEAD" || branch.getNumBytesAsUTF8() > 200)
            return tr("브랜치 이름은 1~200바이트이며 대시로 시작하거나 HEAD일 수 없습니다.");
        if (branch.containsAnyOf(" ~^:?*[\\") || branch.contains("..") || branch.endsWith("/") || branch.endsWith(".lock") || branch.contains("@{"))
            return tr("공백과 ~ ^ : ? * [ \\ 문자, ‘..’는 브랜치 이름에 쓸 수 없습니다.");
        return {};
    };
    QuickPick::ask(*this, tr("새 브랜치 이름"), origin.isEmpty() ? tr("현재 커밋에서 브랜치를 만들고 엽니다. Enter로 확인합니다.")
            : origin + tr("에서 브랜치를 만들고 엽니다. Enter로 확인합니다."),
        [this, commit](const juce::String& name) { controller_.createAndSwitchBranch(name.trim().toStdString(), commit); }, validate);

}

void Workspace::openBranchPicker()
{
    const auto& repository = controller_.versionRepository();
    if (!repository || !repository->initialised) return;

    const auto createFrom = [this](std::optional<std::string> commit, juce::String origin) { askBranchName(std::move(commit), std::move(origin)); };

    std::vector<QuickPickItem> items;
    items.push_back({ tr("+ 새 브랜치 만들기…"), {}, {}, [createFrom] { createFrom({}, {}); } });
    items.push_back({ tr("+ 다음에서 새 브랜치 만들기…"), {}, {}, [this, createFrom] {
        std::vector<QuickPickItem> sources;
        for (const auto& branch : controller_.branchList()) {
            const auto name = juce::String::fromUTF8(branch.name.c_str());
            sources.push_back({ name, juce::String(branch.head.substr(0, 8)), {}, [createFrom, branch, name] { createFrom(branch.head, name); } });
        }
        for (const auto& entry : controller_.versionGraph().entries)
            sources.push_back({ juce::String(entry.commit.substr(0, 8)), juce::String::fromUTF8(entry.subject.c_str()), {},
                [createFrom, commit = entry.commit] { createFrom(commit, juce::String(commit.substr(0, 8))); } });
        QuickPick::show(*this, tr("새 브랜치를 시작할 브랜치나 커밋 선택"), std::move(sources));
    } });
    items.push_back({ tr("브랜치"), {}, {}, {}, true });
    for (const auto& branch : controller_.branchList()) {
        const auto name = juce::String::fromUTF8(branch.name.c_str());
        const bool current = branch.name == repository->branch;
        auto description = juce::String(branch.head.substr(0, 8));
        if (current) description = tr("현재 · ") + description;
        else if (branch.workspace && branch.managedWorkspace) description += tr(" · 작업 공간 보존됨");
        items.push_back({ name, description, {}, [this, target = branch.name] { controller_.switchBranch(target); }, false, !current });
    }
    QuickPick::show(*this, tr("전환할 브랜치 선택"), std::move(items));
}

void Workspace::showAssistant()
{
    if (!assistantControl_) {
        try {
            if (!controlCommands_) controlCommands_ = std::make_unique<ControlCommands>(controller_, timeline_);

            assistantControlDirectory_ = juce::File::getSpecialLocation(juce::File::tempDirectory)
                .getChildFile("ayotbi-assistant-" + juce::Uuid().toString());
            assistantControl_ = std::make_unique<ControlServer>([safe = juce::Component::SafePointer(this)](
                std::string_view method, const control::Json& params) {
                using control::Json;
                if (!safe || !safe->controlCommands_) return Json { { "ok", false }, { "code", "app_closing" } };

                if (method == "assistant.hostedSession") {
                    const auto origin = collaboration::configuredOrigin();
                    if (!collaboration::validOrigin(origin))
                        return Json { { "ok", false }, { "code", "assistant_unavailable" },
                            { "message", "AI 편집 서버가 설정되지 않았습니다." } };
                    try {
                        const auto token = collaboration::readCredential(origin);
                        if (token.isNotEmpty()) return Json { { "origin", origin.toStdString() }, { "token", token.toStdString() } };
                    } catch (const collaboration::AccountError&) {
                        return Json { { "ok", false }, { "code", "credential_store_unavailable" },
                            { "message", "운영체제 자격 증명 저장소에 접근하지 못했습니다." } };
                    }
                    return Json { { "ok", false }, { "code", "authentication_required" },
                        { "message", "AI 편집을 사용하려면 도구 → 협업 계정에서 로그인해주세요." } };
                }
                if (method == "context.get") {
                    const auto section = params.value("section", std::string());
                    if (section == "assistant" || section == "summary")
                        return safe->controlCommands_->dispatch(method, params);
                }
                if (method == "edit.preview" || method == "edit.apply" || method == "edit.undo" || method == "edit.result")
                    return safe->controlCommands_->dispatch(method, params);

                return Json { { "ok", false }, { "code", "unknown_method" } };
            }, assistantControlDirectory_);
        } catch (const std::exception&) {
            if (assistantControlDirectory_ != juce::File()) assistantControlDirectory_.deleteFile();
            assistantControlDirectory_ = juce::File();
            showStatus(tr("AI 편집 연결을 시작하지 못했습니다."));
            return;
        }
    }

    const auto source = controller_.snapshot();
    if (!assistant_ || assistantGeneration_ != source.generation) {
        const auto workspaceKey = controller_.folder().getFullPathName() + "\n" + juce::String(source.project->id);
        assistant_ = makeAssistantPanel(assistantControl_->instanceId(), assistantControlDirectory_, workspaceKey, source.revision,
            [this] { return controlCommands_->assistantContext(); },
            [this](const juce::String& request) {
                auto query = request;
                const auto current = controller_.snapshot();
                const auto& project = *current.project;
                const auto tick = project::ticksAtSeconds(project, std::max(0.0, controller_.positionSeconds()));
                if (tick && !project.tempoMap.empty()) {
                    const auto next = std::ranges::upper_bound(project.tempoMap, *tick, {}, &project::TempoPoint::position);
                    const auto tempo = next == project.tempoMap.begin() ? next : std::prev(next);
                    query += ". Project tempo: " + juce::String(tempo->bpm, 1) + " BPM";
                }
                if (const auto& key = project.musicalKey) {
                    query += ". Project key: " + juce::MidiMessage::getMidiNoteName(static_cast<int>(key->root), true, false, 3);
                    switch (key->scale) {
                        case project::Scale::major: query += " major"; break;
                        case project::Scale::naturalMinor: query += " natural minor"; break;
                        case project::Scale::harmonicMinor: query += " harmonic minor"; break;
                        case project::Scale::dorian: query += " dorian"; break;
                        case project::Scale::mixolydian: query += " mixolydian"; break;
                        case project::Scale::majorPentatonic: query += " major pentatonic"; break;
                        case project::Scale::minorPentatonic: query += " minor pentatonic"; break;
                    }
                }

                const auto selected = browser_->selectedSpliceSampleContext();
                if (selected.isNotEmpty()) query += ". Selected sample for reference: " + selected;
                showSidebar(SidebarView::browser);
                browser_->openSplice(query);
            });
        assistantGeneration_ = source.generation;
        assistantContent_.addAndMakeVisible(*assistant_);
    }
    if (assistantWidth_ == 0) assistantWidth_ = lastAssistantWidth_;
    resized();
    repaint();
}

void Workspace::closeAssistant()
{
    if (assistantWidth_ >= 320) lastAssistantWidth_ = assistantWidth_;
    assistantWidth_ = 0;
    resized();
    repaint();
    storeLayoutPreferences();
    timeline_.grabKeyboardFocus();
}

void Workspace::openCommandPalette()
{
    std::vector<QuickPickItem> items;
    const auto names = getMenuBarNames();
    for (int index = 0; index < names.size(); ++index) {
        const auto menu = getMenuForIndex(index, names[index]);
        std::function<void(const juce::PopupMenu&, const juce::String&)> collect = [&](const juce::PopupMenu& source, const juce::String& prefix) {
            for (juce::PopupMenu::MenuItemIterator iterator(source); iterator.next();) {
                const auto& item = iterator.getItem();
                if (item.isSeparator || item.isSectionHeader) continue;
                const auto label = item.text.upToFirstOccurrenceOf("\t", false, false);
                if (item.subMenu != nullptr) { collect(*item.subMenu, prefix + label + ": "); continue; }
                if (!item.action) continue;
                items.push_back({ prefix + label, item.text.fromFirstOccurrenceOf("\t", false, false), {}, item.action, false, item.isEnabled });
            }
        };
        collect(menu, names[index] + ": ");
    }
    const auto& repository = controller_.versionRepository();
    const bool initialised = repository && repository->initialised;
    items.push_back({ tr("Git: 커밋"), tr("⌘Enter"), {}, [this] { showSidebar(SidebarView::sourceControl); sourceControl_.commit(); }, false, initialised });
    items.push_back({ tr("Git: 브랜치 전환…"), {}, {}, [this] { requestBranchPicker(); }, false, initialised });
    items.push_back({ tr("Git: 새로고침"), {}, {}, [this] { controller_.refreshVersions(); }, false, initialised });
    items.push_back({ tr("Git: 소스 제어 보기"), shortcutLabel(ShortcutAction::sourceControl), {}, [this] { showSidebar(SidebarView::sourceControl); sourceControl_.focusMessage(); } });
    if (sourceControl_.onSync) items.push_back({ tr("Git: 동기화"), {}, {}, sourceControl_.onSync, false, initialised });
    if (sourceControl_.onPull) items.push_back({ tr("Git: 내려받기"), {}, {}, sourceControl_.onPull, false, initialised });
    if (sourceControl_.onPush) items.push_back({ tr("Git: 밀어넣기"), {}, {}, sourceControl_.onPush, false, initialised });
    if (sourceControl_.onFetch) items.push_back({ tr("Git: 가져오기"), {}, {}, sourceControl_.onFetch, false, initialised });
    if (controller_.remoteTracksCurrentBranch() && controller_.remoteCounts() && controller_.remoteCounts()->first > 0)
        items.push_back({ tr("Git: 가져온 원격 브랜치 병합"), {}, {}, [this] { controller_.mergeFetchedBranch(); } });
    if (controller_.pullMergePending()) items.push_back({ tr("Git: 병합 중단"), {}, {}, [this] { controller_.abortPullMerge(); } });
    if (sourceControl_.onShowOutput) items.push_back({ tr("Git: 출력 보기"), {}, {}, sourceControl_.onShowOutput });
    std::stable_sort(items.begin(), items.end(), [](const auto& a, const auto& b) { return a.label.startsWith("Git:") && !b.label.startsWith("Git:"); });
    QuickPick::show(*this, tr("명령 입력"), std::move(items));
}

void Workspace::openCompare(std::optional<project::MusicObject> object, bool startComparison)
{
    if (startComparison) {
        if (controller_.busy() || controller_.inputActive()) {
            showStatus(tr("진행 중인 작업을 마친 뒤 비교해주세요."));
            return;
        }
        const auto& comparison = controller_.versionComparison();
        const auto& repository = controller_.versionRepository();
        const bool current = comparison && repository && repository->head && comparison->beforeCommit == *repository->head
            && comparison->afterCommit == "Working copy" && controller_.workingChangesCurrent()
            && comparison->changes == controller_.workingChanges();
        if (!current) controller_.compareWorkingVersion();
    }
    if (!compare_) {
        compare_ = std::make_unique<CompareEditor>(controller_);
        compare_->onDetails = [this] {
            showTool(createVersionReviewPanel(controller_, controller_.versionAuthor().value_or(version::Author {})), nullptr, tr("비교·병합"));
        };
        compare_->onReveal = [this](const project::MusicObject& target) { showEditor(false); revealObject(target); };
        addChildComponent(*compare_);
    }
    compare_->focus(object);
    showEditor(true);
}

void Workspace::showEditor(bool compare)
{
    showingCompare_ = compare && compare_ != nullptr;
    if (compare_) compare_->setVisible(showingCompare_);
    viewport_.setVisible(!showingCompare_);
    arrangementTab_.setToggleState(!showingCompare_, juce::dontSendNotification);
    compareTab_.setToggleState(showingCompare_, juce::dontSendNotification);
    resized();
    repaint();
}

void Workspace::closeCompare()
{
    if (compare_) removeChildComponent(compare_.get());
    compare_.reset();
    showEditor(false);
}

void Workspace::revealObject(const project::MusicObject& object)
{
    using Kind = project::MusicObjectKind;
    const auto source = controller_.snapshot();
    const auto& project = *source.project;
    const auto trackOfPlugin = [&](const project::Id& plugin) -> project::Id {
        for (const auto& [id, track] : project.tracks)
            if (std::find(track.pluginChain.begin(), track.pluginChain.end(), plugin) != track.pluginChain.end()) return id;
        return {};
    };
    switch (object.kind) {
        case Kind::track:
            if (project.tracks.contains(object.id)) { timeline_.selectTrack(object.id); return; }
            break;
        case Kind::audioClip:
        case Kind::midiClip:
            if (project.audioClips.contains(object.id) || project.midiClips.contains(object.id)) { timeline_.selectClip(object.id); return; }
            break;
        case Kind::pattern:
            for (const auto& [id, clip] : project.midiClips)
                if (clip.patternId == object.id) { timeline_.selectClip(id); return; }
            break;
        case Kind::plugin:
            if (const auto track = trackOfPlugin(object.id); !track.empty()) {
                timeline_.selectTrack(track);
                openDetail(DetailTab::device);
                return;
            }
            break;
        case Kind::automationLane:
        case Kind::automationPoint:
            openDetail(DetailTab::automation);
            return;
        case Kind::project: case Kind::audioAsset: case Kind::note: case Kind::route: case Kind::tempoPoint:
        case Kind::timeSignature: case Kind::midiControl: case Kind::timelineMarker: case Kind::takeGroup:
            break;
    }
    showStatus(tr("이 변경은 현재 편곡에 표시할 대상이 없습니다. 변경 비교에서 확인하세요."));
}

void Workspace::refreshSourceControlStatus()
{
    const auto& repository = controller_.versionRepository();
    if (!repository || !repository->initialised) {
        statusBar_.setBranch({}, {});
        statusBar_.setSync({}, {}, false);
        return;
    }

    const bool transferring = controller_.remoteTransferring();
    if (!controller_.remoteLink()) {
        statusBar_.setSync(controller_.remoteLinkLoaded() ? tr("게시") : juce::String(), tr("원격 연결을 설정하고 브랜치를 게시합니다."), transferring, true);
    } else if (!controller_.remoteTracksCurrentBranch()) {
        statusBar_.setSync(tr("게시"), tr("현재 브랜치를 원격에 게시합니다."), transferring, true);
    } else if (const auto& counts = controller_.remoteCounts()) {
        statusBar_.setSync(juce::String(counts->first) + juce::String::fromUTF8("↓ ") + juce::String(counts->second) + juce::String::fromUTF8("↑"),
            tr("원격과 동기화 · 받을 커밋 ") + juce::String(counts->first) + tr("개, 보낼 커밋 ") + juce::String(counts->second) + tr("개"), transferring);
    } else {
        statusBar_.setSync(tr("동기화"), tr("원격 변경을 내려받은 뒤 보낼 커밋을 밀어넣습니다."), transferring);
    }

    const bool unrecorded = controller_.dirty() || controller_.storedDocumentHash() != repository->committedSourceHash;
    const auto branch = juce::String::fromUTF8(repository->branch.c_str());
    statusBar_.setBranch(branch + (unrecorded ? "*" : ""), branch + tr(unrecorded ? " · 기록하지 않은 변경 있음" : " · 변경 없음")
        + tr(" · 클릭해 브랜치를 전환하거나 만듭니다"));
}

void Workspace::paint(juce::Graphics& g)
{
    g.fillAll(background);
    g.setColour(surface);
    g.fillRect(getLocalBounds().withHeight(menuBarHeight + transportHeight));
    drawBrandWordmark(g, juce::Rectangle<float>(menuInset, 0.0f, brandWidth, menuBarHeight).reduced(0.0f, 6.0f), text);
    g.setColour(separator);
    g.fillRect(0, menuBarHeight + transportHeight - 1, getWidth(), 1);
    if (sidebarContent_.getWidth() > 0) {
        const auto area = sidebarContent_.getBounds();
        g.fillRect(area.getRight() - 1, area.getY(), 1, area.getHeight());
    }
    if (assistantContent_.getWidth() > 0) {
        const auto area = assistantContent_.getBounds();
        g.setColour(surface);
        g.fillRect(area);
        g.setColour(separator);
        g.fillRect(area.getX(), area.getY(), 1, area.getHeight());
    }
    if (tool_ && detailHeight_ >= dockHeaderHeight) {
        const auto area = toolViewport_.getBounds().withTop(detailTitle_.getY());
        g.setColour(surface);
        g.fillRect(area);
        g.setColour(separator);
        g.fillRect(area.getX(), area.getY(), area.getWidth(), 1);
    }
}

void Workspace::resized()
{
    auto bounds = getLocalBounds();
    layoutMenuBar(bounds.removeFromTop(menuBarHeight));
    layoutTransport(bounds.removeFromTop(transportHeight));
    statusBar_.setBounds(bounds.removeFromBottom(StatusBar::height));
    activity_.setBounds(bounds.removeFromLeft(ActivityBar::width));

    const bool sidebarOpen = sidebarView_ != SidebarView::none;
    const auto panelBudget = juce::jmax(0, bounds.getWidth() - minimumArrangementWidth);
    const auto rightWidth = assistant_ ? juce::jmin(assistantWidth_, panelBudget) : 0;
    const auto sidebarArea = bounds.removeFromLeft(sidebarOpen ? juce::jmin(sidebarWidth_, panelBudget - rightWidth) : 0);
    sidebarContent_.setBounds(sidebarArea);
    sidebarContent_.setVisible(sidebarArea.getWidth() > 0);
    for (auto* view : std::initializer_list<juce::Component*> { browser_.get(), &sourceControl_, &reviews_ })
        if (view->isVisible()) view->setBounds(0, 0, juce::jmax(minimumSidebarWidth, sidebarArea.getWidth()) - 1, sidebarArea.getHeight());
    sidebarHandle_.setCollapsed(sidebarArea.getWidth() == 0);
    sidebarHandle_.setBounds(juce::jmax(sidebarArea.getX(), sidebarArea.getRight() - 3), sidebarArea.getY(), 6, sidebarArea.getHeight());

    layoutAssistant(bounds.removeFromRight(rightWidth));
    layoutDock(bounds);
    const bool tabs = compare_ != nullptr;
    for (auto* tab : std::initializer_list<juce::Component*> { &arrangementTab_, &compareTab_, &closeCompare_ }) tab->setVisible(tabs);
    if (tabs) {
        auto strip = bounds.removeFromTop(28).reduced(8, 2);
        compareTab_.setButtonText(juce::String::fromUTF8("비교 · ") + compare_->title());
        arrangementTab_.setBounds(strip.removeFromLeft(72));
        strip.removeFromLeft(2);
        compareTab_.setBounds(strip.removeFromLeft(juce::jmin(260, strip.getWidth() - 30)));
        closeCompare_.setBounds(strip.removeFromLeft(24).withSizeKeepingCentre(22, 22));
        compare_->setBounds(bounds);
    }
    viewport_.setBounds(bounds);
    refreshTimeline();
    sidebarHandle_.toFront(false);
    if (assistant_) assistantHandle_.toFront(false);
}

void Workspace::layoutMenuBar(juce::Rectangle<int> area)
{
    area = area.reduced(menuInset, 2);
    area.removeFromLeft(brandWidth + brandGap);
    projectTitle_.setBounds(area.removeFromLeft(juce::jmin(260, area.getWidth() / 4)));
    if (getWidth() < fullTransportWidth)
        layoutEditActions(area.removeFromRight(transportActionsWidth));
    assistantButton_.setBounds(area.removeFromRight(82).reduced(3, 2));
    menuBar_.setBounds(area);
}

void Workspace::layoutTransport(juce::Rectangle<int> area)
{
    if (getWidth() >= fullTransportWidth)
        layoutEditActions(area.removeFromRight(transportActionsWidth));

    controlBar_.setBounds(area.withTrimmedBottom(1));
}

void Workspace::layoutEditActions(juce::Rectangle<int> area)
{
    auto row = area.withSizeKeepingCentre(area.getWidth() - 12, 28);
    save_.setBounds(row.removeFromRight(56));
    row.removeFromRight(4);
    redo_.setBounds(row.removeFromRight(72));
    row.removeFromRight(4);
    undo_.setBounds(row);
}

void Workspace::layoutDock(juce::Rectangle<int>& area)
{
    if (!tool_) return;

    const auto bottom = area.getBottom();
    const auto height = juce::jlimit(0, juce::jmax(0, area.getHeight() - minimumArrangementHeight), detailHeight_);
    auto detail = area.removeFromBottom(height);
    detailHandle_.setCollapsed(height == 0);
    detailHandle_.setBounds(detail.getX(), juce::jmin(detail.getY() - 3, bottom - 6), detail.getWidth(), 6);
    const bool contentVisible = height >= dockHeaderHeight;
    for (auto* child : std::initializer_list<juce::Component*> { &toolViewport_, &detailTitle_, &closeTool_, &clipTab_, &plugins_, &mixer_, &automation_ })
        child->setVisible(contentVisible);
    if (!contentVisible) {
        detailHandle_.toFront(false);
        return;
    }
    auto header = detail.removeFromTop(dockHeaderHeight).reduced(8, 3);
    closeTool_.setBounds(header.removeFromRight(24).withSizeKeepingCentre(24, 24));
    for (auto* tab : { &clipTab_, &plugins_, &mixer_, &automation_ }) {
        tab->setBounds(header.removeFromLeft(64));
        header.removeFromLeft(2);
    }
    header.removeFromLeft(10);
    detailTitle_.setBounds(header);
    toolViewport_.setBounds(detail);
    if (static_cast<bool>(tool_->getProperties().getWithDefault("detailFlexible", false))) {
        const auto& properties = tool_->getProperties();
        const auto width = toolViewport_.getWidth();
        const int minimumWidth = properties.getWithDefault("detailStackedWidth", 0);
        int minimum = properties.getWithDefault("detailMinimumHeight", 160);
        if (width - toolViewport_.getScrollBarThickness() < minimumWidth)
            minimum = properties.getWithDefault("detailStackedHeight", minimum);
        const auto contentHeight = juce::jmax(minimum, toolViewport_.getHeight());
        const auto scrollbar = contentHeight > toolViewport_.getHeight() ? toolViewport_.getScrollBarThickness() : 0;
        tool_->setSize(width - scrollbar, contentHeight);
    }
    detailHandle_.toFront(false);
}

void Workspace::layoutAssistant(juce::Rectangle<int> area)
{
    assistantContent_.setBounds(area);
    const bool visible = assistant_ && area.getWidth() > 0;
    assistantContent_.setVisible(visible);
    assistantButton_.setToggleState(visible, juce::dontSendNotification);
    assistantHandle_.setVisible(assistant_ != nullptr);
    if (!assistant_) return;

    // Keep a usable internal layout while the pane is being dragged through narrow widths.
    auto content = juce::Rectangle<int>(juce::jmax(minimumAssistantContentWidth, area.getWidth()), area.getHeight()).withTrimmedLeft(1);
    auto header = content.removeFromTop(dockHeaderHeight).reduced(8, 3);
    closeAssistant_.setBounds(header.removeFromRight(24).withSizeKeepingCentre(24, 24));
    assistantTitle_.setBounds(header);
    assistant_->setBounds(content);
    assistantHandle_.setCollapsed(area.getWidth() == 0);
    assistantHandle_.setBounds(juce::jmin(area.getX() - 3, getWidth() - 6), area.getY(), 6, area.getHeight());
}

void Workspace::restoreDetailHeight()
{
    if (detailHeight_ >= dockHeaderHeight) return;
    detailHeight_ = lastDetailHeight_;
    resized();
    repaint();
}

bool Workspace::isDetailTab(const juce::TextButton* button) const
{
    return button == &clipTab_ || button == &plugins_ || button == &mixer_ || button == &automation_;
}

void Workspace::showDetail(juce::TextButton& tab)
{
    if (activeTab_ == &tab) {
        restoreDetailHeight();
        if (auto* clip = dynamic_cast<ClipDetail*>(tool_.get())) clip->refresh();
        return;
    }
    if (tab.onClick) tab.onClick();
}

void Workspace::openDetail(DetailTab tab)
{
    detailDismissed_ = false;
    switch (tab) {
    case DetailTab::clip: showDetail(clipTab_); break;
    case DetailTab::device: showDetail(plugins_); break;
    case DetailTab::mixer: showDetail(mixer_); break;
    case DetailTab::automation: showDetail(automation_); break;
    case DetailTab::takes: showDetail(takes_); break;
    }
}

void Workspace::toggleDetail()
{
    if (tool_) {
        if (detailHeight_ < dockHeaderHeight) restoreDetailHeight();
        else { detailDismissed_ = true; closeTool(); }
        return;
    }
    detailDismissed_ = false;
    showDetail(lastDetailTab_ != nullptr ? *lastDetailTab_ : clipTab_);
}

void Workspace::applyCrossfade()
{
    const auto& selected = timeline_.selectedClips();
    if (selected.size() != 2) return;

    const auto source = controller_.snapshot();
    controller_.applyClipCommands(project::planAudioCrossfade(*source.project, *selected.begin(), *selected.rbegin()), source);
}

juce::StringArray Workspace::getMenuBarNames()
{
    return { tr("프로젝트"), tr("편집"), tr("재생"), tr("보기"), tr("트랙"), tr("도구") };
}

juce::PopupMenu Workspace::getMenuForIndex(int index, const juce::String&)
{
    juce::PopupMenu menu;
    const auto safe = juce::Component::SafePointer(this);
    const auto add = [&](juce::String name, auto action, bool enabled = true, bool checked = false) {
        menu.addItem(std::move(name), enabled, checked, [safe, action] { if (safe) action(*safe); });
    };
    const auto menuLabel = [&](juce::String label, ShortcutAction action) {
        const auto shortcut = shortcutLabel(action);
        return shortcut.isEmpty() ? label : label + "\t" + shortcut;
    };
    const auto addCommand = [&](const char* label, ShortcutAction action, bool enabled = true, bool checked = false) {
        add(menuLabel(tr(label), action), [action](Workspace& w) { w.runShortcut(action); }, enabled, checked);
    };
    const auto addButton = [&](juce::TextButton& button, bool checked = false, std::optional<ShortcutAction> shortcut = {}) {
        auto label = shortcut ? menuLabel(button.getButtonText(), *shortcut) : button.getButtonText();
        menu.addItem(std::move(label), button.isEnabled(), checked,
            [target = juce::Component::SafePointer(&button)] {
                if (target && target->isEnabled() && target->onClick) target->onClick();
            });
    };
    const bool available = !controller_.busy() && !controller_.editingLocked() && !controller_.inputActive();
    const auto source = controller_.snapshot();
    switch (index) {
        case 0: {
            const auto canOpen = controller_.projectOpeningAvailable();
            add(tr("새 프로젝트"), [](Workspace& w) { w.createDefaultProject(); }, available);
            addCommand("빈 프로젝트 만들기", ShortcutAction::newEmptyProject, available);
            addCommand("프로젝트 템플릿…", ShortcutAction::newProject, available);
            addCommand("프로젝트 열기…", ShortcutAction::openProject, canOpen);
            add(tr("프로젝트 폴더 열기…"), [](Workspace& w) { w.chooseOpenProject(true); }, canOpen);
            juce::PopupMenu recent;
            for (const auto& path : recentProjects_) {
                if (!juce::File::isAbsolutePath(path)) continue;

                const auto folder = juce::File(path);
                const bool present = folder.getChildFile("project.json").existsAsFile();
                const auto label = present ? folder.getFileName() : folder.getFileName() + tr(" · 경로 찾기…");
                recent.addItem(label, canOpen, false, [safe, folder] {
                    if (!safe) return;
                    if (folder.getChildFile("project.json").existsAsFile()) safe->openProject(folder);
                    else safe->chooseOpenProject(true, folder.getParentDirectory());
                });
            }
            menu.addSubMenu(tr("최근 프로젝트"), recent, canOpen && recent.getNumItems() > 0);
            menu.addSeparator();
            addButton(save_, false, ShortcutAction::save);
            addCommand("다른 이름으로 저장…", ShortcutAction::saveAs, canSave());
            add(tr("휴대용 프로젝트 폴더 만들기…"), [](Workspace& w) { w.choosePackDestination(); }, available);
            add(tr("누락 미디어 재연결"), [](Workspace& w) { w.showMissingMedia(); }, controller_.missingMedia().has_value());
            add(tr("미사용 미디어 보관함"), [](Workspace& w) {
                w.showTool(createUnusedMediaPanel(w.controller_), nullptr, tr("미사용 미디어 보관함"));
            }, available);
            addButton(import_, false, ShortcutAction::importAudio);
            addButton(render_, activeTab_ == &render_, ShortcutAction::bounce);
            addButton(recovery_, activeTab_ == &recovery_);
            addButton(demo_);
            break;
        }
        case 1:
            addButton(undo_, false, ShortcutAction::undo);
            addButton(redo_, false, ShortcutAction::redo);
            menu.addSeparator();
            add(menuLabel(tr("재생 위치에서 분할"), ShortcutAction::splitAtPlayhead), [](Workspace& w) { w.timeline_.splitSelected(); }, available && !timeline_.selectedClips().empty());
            add(tr("크로스페이드"), [](Workspace& w) { w.applyCrossfade(); }, available && timeline_.selectedClips().size() == 2);
            add(menuLabel(tr("클립 삭제"), ShortcutAction::deleteSelection), [](Workspace& w) { w.timeline_.deleteSelected(); }, available && !timeline_.selectedClips().empty());
            break;
        case 2: {
            addCommand("재생·정지", ShortcutAction::playPause);
            addCommand("녹음", ShortcutAction::record, available || controller_.inputActive());
            addCommand("처음으로 이동", ShortcutAction::goToBeginning, !controller_.inputActive());
            addCommand("재생 위치 입력", ShortcutAction::goToPosition, !controller_.inputActive());
            addCommand("루프", ShortcutAction::cycle, available,
                controller_.playbackLoop().value_or(PlaybackLoop {}).enabled);
            addCommand("펀치 녹음", ShortcutAction::autopunch, available && controller_.playbackLoop().has_value(),
                controller_.punchRange().has_value());
            menu.addSeparator();
            add(tr("템포 입력"), [](Workspace& w) { w.controlBar_.beginTempoEdit(); }, available);
            menu.addSubMenu(tr("박자"), makeMeterMenu(*this, controller_, source, {}, available), available);
            juce::PopupMenu snap;
            auto& grid = controlBar_.grid();
            for (int i = 0; i < grid.getNumItems(); ++i) {
                const auto division = static_cast<project::GridDivision>(grid.getItemId(i));
                snap.addItem(grid.getItemText(i), available && project::gridStep(*source.project, division).has_value(),
                    controller_.gridDivision() == division,
                    [safe, division] { if (safe && !safe->controller_.inputActive()) safe->controller_.setGridDivision(division); });
            }
            menu.addSubMenu(tr("스냅 격자"), snap);
            addCommand("메트로놈 켜기·끄기", ShortcutAction::metronome, available, controller_.metronome() != MetronomeMode::off);
            juce::PopupMenu clickModes;
            for (const auto& [mode, label] : { std::pair { MetronomeMode::off, "끄기" },
                     { MetronomeMode::playbackAndRecording, "재생 및 녹음 중" }, { MetronomeMode::recordingOnly, "녹음 중에만" } }) {
                clickModes.addItem(tr(label), available, mode == controller_.metronome(),
                    [safe, mode] { if (safe) safe->controller_.setMetronome(mode); });
            }
            menu.addSubMenu(tr("메트로놈 모드"), clickModes);
            juce::PopupMenu count;
            for (const auto& [mode, label] : { std::pair { engine::RecordingCountIn::off, "끄기" },
                     { engine::RecordingCountIn::oneBar, "1마디" }, { engine::RecordingCountIn::twoBars, "2마디" } }) {
                count.addItem(tr(label), available, mode == controller_.recordingCountIn(),
                    [safe, mode] { if (safe) safe->controller_.setRecordingCountIn(mode); });
            }
            menu.addSubMenu(tr("녹음 카운트인"), count);
            break;
        }
        case 3:
            add(tr("작업 화면 세트…"), [](Workspace& w) { w.showWorkspaceLayouts(); });
            menu.addSeparator();
            add(menuLabel(tr("소리 탐색"), ShortcutAction::browser), [](Workspace& w) { w.showSidebar(w.sidebarView_ == SidebarView::browser ? SidebarView::none : SidebarView::browser); },
                true, sidebarView_ == SidebarView::browser);
            add(menuLabel(tr("소스 제어"), ShortcutAction::sourceControl), [](Workspace& w) { w.showSidebar(w.sidebarView_ == SidebarView::sourceControl ? SidebarView::none : SidebarView::sourceControl); },
                true, sidebarView_ == SidebarView::sourceControl);
            add(tr("리뷰"), [](Workspace& w) { w.showSidebar(w.sidebarView_ == SidebarView::reviews ? SidebarView::none : SidebarView::reviews); },
                true, sidebarView_ == SidebarView::reviews);
            add(menuLabel(tr("사이드바 표시"), ShortcutAction::sidebar), [](Workspace& w) { w.showSidebar(w.sidebarView_ == SidebarView::none ? w.lastSidebarView_ : SidebarView::none); },
                true, sidebarView_ != SidebarView::none);
            menu.addSeparator();
            addButton(clipTab_, activeTab_ == &clipTab_);
            addButton(plugins_, activeTab_ == &plugins_);
            addCommand("믹서", ShortcutAction::mixer, mixer_.isEnabled(), activeTab_ == &mixer_);
            addCommand("자동화", ShortcutAction::showAutomation, automation_.isEnabled(), activeTab_ == &automation_);
            add(menuLabel(tr("디테일 뷰 표시"), ShortcutAction::detail), [](Workspace& w) { w.toggleDetail(); }, true, tool_ != nullptr && detailHeight_ > 0);
            menu.addSeparator();
            add(menuLabel(tr("확대"), ShortcutAction::zoomIn), [](Workspace& w) { w.timeline_.zoomBy(1.25); });
            add(menuLabel(tr("축소"), ShortcutAction::zoomOut), [](Workspace& w) { w.timeline_.zoomBy(1.0 / 1.25); });
            add(menuLabel(tr("기본 배율"), ShortcutAction::resetZoom), [](Workspace& w) { w.timeline_.zoomBy(90.0 / w.timeline_.zoom()); });
            add(tr("변경 표시 (HEAD와 다른 트랙·클립)"), [](Workspace& w) { w.showChangeMarks_ = !w.showChangeMarks_; }, true, showChangeMarks_);
            add(tr("모든 트랙 높이 초기화"), [](Workspace& w) { w.timeline_.setTrackHeights({}); w.refresh(); w.storeProjectPreferences(); },
                !timeline_.trackHeights().empty());
            break;
        case 4: {
            addCommand("오디오 트랙 추가", ShortcutAction::newAudioTrack, available);
            addCommand("MIDI 트랙 추가", ShortcutAction::newInstrumentTrack, available);
            menu.addSeparator();
            const auto id = timeline_.selectedTrack();
            const auto track = source.project->tracks.find(id);
            const bool hasAudioTrack = track != source.project->tracks.end() && track->second.kind != project::TrackKind::bus;
            const bool frozen = hasAudioTrack && track->second.frozen.has_value();
            const auto selectBouncedClip = [safe](project::Id clip) {
                if (!safe) return;

                safe->timeline_.selectClip(std::move(clip));
                safe->openDetail(DetailTab::clip);
            };
            add(menuLabel(tr("제자리 바운스"), ShortcutAction::bounceTrack),
                [](Workspace& w) { w.bounceSelectedTrack(); }, available && hasAudioTrack && !frozen);
            add(tr(frozen ? "트랙 고정 해제" : "트랙 고정"), [id, frozen](Workspace& w) {
                w.controller_.setTrackFrozen(id, !frozen);
            }, available && hasAudioTrack);
            if (track != source.project->tracks.end() && track->second.folderId) {
                auto group = project::tracksInFolder(*source.project, *track->second.folderId);
                add(tr("폴더 트랙 바운스"), [group = std::move(group), selectBouncedClip](Workspace& w) {
                    w.controller_.bounceTracks(group, true, selectBouncedClip);
                }, available);
            }
            addButton(trackRender_, activeTab_ == &trackRender_);
            menu.addSeparator();
            addButton(input_, activeTab_ == &input_);
            addButton(midi_, activeTab_ == &midi_);
            addButton(takes_, activeTab_ == &takes_);
            break;
        }
        case 5:
            add(menuLabel(tr("명령 팔레트"), ShortcutAction::commandPalette), [](Workspace& w) { w.openCommandPalette(); });
            addCommand("단축키 설정", ShortcutAction::shortcutSettings);
            addCommand("AI 편집", ShortcutAction::assistant, true, assistant_ && assistantWidth_ > 0);
            add(tr("AI 편집 진단 내보내기…"), [](Workspace& w) { w.chooseAssistantDiagnosticTask(); });
            add(tr("협업 계정…"), [](Workspace& w) {
                w.showTool(createCollaborationPanel(), nullptr, tr("협업 계정"));
            });
            menu.addSeparator();
            addCommand("피아노롤", ShortcutAction::pianoRoll, piano_.isEnabled(), activeTab_ == &piano_);
            for (auto* panel : { &routing_, &markers_ }) addButton(*panel, activeTab_ == panel);

            menu.addSeparator();
            if (checkForUpdates_) {
                add(tr("업데이트 확인…"), [](Workspace& w) {
                    if (!w.checkForUpdates_()) w.showStatus(tr("업데이트 확인이 진행 중입니다."));
                });
            }
            add(tr("Ayotbi 정보"), [](Workspace& w) {
                const auto message = tr("버전 ") + juce::String(build::version.data())
                    + "\nPowered by Tracktion Engine\nSoundTouch, Copyright (c) Olli Parviainen (LGPL 2.1+)";
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon, "Ayotbi", message, tr("확인"), &w);
            });
            break;
        default: break;
    }
    return menu;
}

void Workspace::chooseAssistantDiagnosticTask()
{
    const auto safe = juce::Component::SafePointer(this);
    if (juce::Thread::launch([safe] {
        std::vector<AssistantDiagnosticTask> tasks;
        bool readFailed = false;
        try {
            tasks = recentAssistantDiagnosticTasks();
        } catch (const std::exception&) {
            readFailed = true;
        }

        juce::MessageManager::callAsync([safe, summaries = std::move(tasks), readFailed] {
            if (!safe) return;
            if (readFailed) {
                safe->showStatus(tr("AI 편집 진단을 읽을 수 없습니다."));
                return;
            }
            if (summaries.empty()) {
                safe->showStatus(tr("최근 24시간에 저장된 AI 편집 진단이 없습니다."));
                return;
            }

            const std::map<std::string, juce::String> actions {
                { "inspect", tr("미리보기") }, { "apply", tr("적용") }, { "undo", tr("실행 취소") },
                { "cancel", tr("취소") }, { "refresh", tr("갱신") }, { "restore", tr("복원") },
                { "model", tr("모델 변경") }, { "choose", tr("대상 선택") }, { "resolve", tr("충돌 해결") },
            };
            std::vector<QuickPickItem> items;
            for (const auto& task : summaries) {
                auto outcome = tr("완료");
                if (task.outcome.empty()) outcome = tr("미완료");
                else if (task.outcome == "error") outcome = tr("실패");
                else if (task.outcome == "cancelled") outcome = tr("취소");
                else if (task.outcome == "unknown") outcome = tr("결과 불명");
                else if (task.resultKind == "conflict") outcome = tr("충돌");
                else if (task.resultKind == "choice") outcome = tr("대상 선택 필요");

                items.push_back({ actions.at(task.action), task.time.formatted("%Y-%m-%d %H:%M:%S"), outcome,
                    [safe, id = task.id] { if (safe) safe->saveAssistantDiagnosticTask(id); } });
            }
            QuickPick::show(*safe, tr("최근 24시간 AI 편집 작업 선택"), std::move(items));
        });
    })) return;

    showStatus(tr("AI 편집 진단을 열 수 없습니다."));
}

void Workspace::saveAssistantDiagnosticTask(std::string task)
{
    const auto filename = "ayotbi-ai-diagnostics-" + juce::Time::getCurrentTime().formatted("%Y%m%d-%H%M%S") + ".jsonl";
    const auto target = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile(filename);
    chooser_ = std::make_unique<juce::FileChooser>(tr("AI 편집 진단 저장"), target, "*.jsonl");
    const auto safe = juce::Component::SafePointer(this);
    chooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::warnAboutOverwriting,
        [safe, id = std::move(task)](const juce::FileChooser& chooser) {
            if (!safe || chooser.getResult() == juce::File()) return;
            const auto destination = chooser.getResult();
            if (!destination.hasFileExtension("jsonl")) {
                safe->showStatus(tr("진단 파일 이름을 .jsonl로 저장해주세요."));
                return;
            }
            if (juce::Thread::launch([safe, id, destination] {
                const char* message = "AI 편집 진단을 저장할 수 없습니다.";
                try {
                    message = exportAssistantDiagnostics(id, destination)
                        ? "AI 편집 진단을 저장했습니다." : "선택한 AI 편집 진단이 보관 기간을 지났습니다.";
                } catch (const std::exception&) {
                    // Show the save error without including the destination path.
                }
                juce::MessageManager::callAsync([safe, message] { if (safe) safe->showStatus(tr(message)); });
            })) return;

            safe->showStatus(tr("AI 편집 진단을 저장할 수 없습니다."));
        });
}

void Workspace::selectInputTrack(const project::Id& id, bool monitor)
{
    if (monitor && controller_.monitoringTracks().contains(id) && !controller_.recording()) {
        controller_.stopInput();
        return;
    }
    if (controller_.inputActive() || controller_.busy() || controller_.editingLocked()) return;

    const auto source = controller_.snapshot();
    const auto track = source.project->tracks.find(id);
    if (track == source.project->tracks.end() || track->second.kind == project::TrackKind::bus || !track->second.enabled) return;
    if (track->second.frozen) {
        showStatus(tr("녹음하려면 트랙 고정을 해제해주세요."));
        return;
    }

    const bool midi = track->second.kind == project::TrackKind::midi;
    const auto audioTracks = armedAudioTracks();
    auto& tab = midi && (monitor || audioTracks.empty()) ? midi_ : input_;
    if (!monitor && armedTracks_.erase(id) != 0) {
        timeline_.setInputTracks(armedTracks_, controller_.monitoringTracks());
        showStatus(tr("녹음 준비 해제"));
        return;
    }

    timeline_.selectTrack(id);
    if (activeTab_ != &tab) tab.onClick();
    auto* panel = dynamic_cast<InputPanel*>(tool_.get());
    const auto& target = midi && &tab == &input_ ? audioTracks.front() : id;
    if (!panel || !panel->selectInputTrack(target)) return;

    if (monitor) {
        if (panel->canStartInput()) panel->beginInput(false);
        else showStatus(tr("입력 장치와 트랙을 설정한 뒤 I를 다시 누르세요."));
        return;
    }

    if (midi) {
        if (const auto previous = armedMidiTrack(); !previous.empty()) armedTracks_.erase(previous);
    } else if (audioTracks.size() >= static_cast<std::size_t>(engine::maxRecordingInputChannels)) {
        showStatus(tr("장치 입력은 최대 32채널까지 준비할 수 있습니다."));
        return;
    }

    armedTracks_.insert(id);
    timeline_.setInputTracks(armedTracks_, controller_.monitoringTracks());
    showStatus(juce::String::fromUTF8(track->second.name.c_str()) + tr(" · 녹음 준비"));
}

std::vector<project::Id> Workspace::armedAudioTracks() const
{
    const auto source = controller_.snapshot();
    std::vector<project::Id> tracks;
    for (const auto& id : source.project->trackOrder)
        if (armedTracks_.contains(id) && source.project->tracks.at(id).kind == project::TrackKind::audio)
            tracks.push_back(id);

    return tracks;
}

project::Id Workspace::armedMidiTrack() const
{
    const auto source = controller_.snapshot();
    const auto found = std::ranges::find_if(source.project->trackOrder, [&](const auto& id) {
        return armedTracks_.contains(id) && source.project->tracks.at(id).kind == project::TrackKind::midi;
    });
    return found == source.project->trackOrder.end() ? project::Id {} : *found;
}

void Workspace::toggleRecord()
{
    if (controller_.inputActive()) {
        controller_.stopInput();
        return;
    }
    if (controller_.busy() || controller_.editingLocked()) return;

    const auto audio = armedAudioTracks();
    const auto track = audio.empty() ? armedMidiTrack() : audio.front();
    if (track.empty()) {
        showStatus(tr("트랙 헤더에서 녹음 대상을 먼저 준비하세요."));
        return;
    }

    auto& tab = audio.empty() ? midi_ : input_;
    if (activeTab_ != &tab) tab.onClick();
    auto* panel = dynamic_cast<InputPanel*>(tool_.get());
    if (panel && panel->selectInputTrack(track) && panel->canStartInput()) {
        panel->beginInput(true);
        return;
    }

    showStatus(tr("녹음 패널에서 입력 장치를 선택하세요."));
}

void Workspace::openProject(const juce::File& folder)
{
    const auto current = controller_.folder().getFullPathName();
    if (controller_.storedDocumentHash()) {
        recentProjects_.removeString(current);
        recentProjects_.insert(0, current);
    }

    controller_.open(folder);
}

void Workspace::chooseOpenProject(bool selectFolder, juce::File startingFolder)
{
    if (!startingFolder.isDirectory()) startingFolder = controller_.folder();
    const auto title = selectFolder ? tr("project.json이 있는 프로젝트 폴더 열기") : tr("project.json 열기");
    chooser_ = std::make_unique<juce::FileChooser>(title, startingFolder, selectFolder ? "*" : "project.json");
    const auto selection = selectFolder ? juce::FileBrowserComponent::canSelectDirectories : juce::FileBrowserComponent::canSelectFiles;
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | selection, [safe = juce::Component::SafePointer(this)](const juce::FileChooser& chooser) {
        const auto selected = chooser.getResult();
        if (!safe || selected == juce::File {}) return;

        const auto folder = selected.isDirectory() ? selected : selected.getParentDirectory();
        if (!folder.getChildFile("project.json").existsAsFile()) {
            safe->showStatus(tr("선택한 폴더에 project.json이 없습니다. 프로젝트 폴더를 다시 선택하세요."));
            return;
        }
        safe->openProject(folder);
    });
}

void Workspace::chooseSaveDestination(bool saveAs, DesktopController::SaveCompletion completion)
{
    if (saveChooser_ || !canSave()) return;

    const auto source = controller_.snapshot();
    const auto folder = controller_.folder();
    const bool hasUserFolder = controller_.storedDocumentHash() && !folder.getChildFile(".local/ayotbi-workspace.json").existsAsFile();
    auto parent = hasUserFolder ? folder.getParentDirectory()
        : juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
    if (!parent.isDirectory()) parent = juce::File::getSpecialLocation(juce::File::userHomeDirectory);
    auto name = juce::File::createLegalFileName(juce::String::fromUTF8(source.project->name.c_str()));
    if (name.isEmpty()) name = tr("새 프로젝트");
    const auto initial = parent.getNonexistentChildFile(name, {}, false);
    saveChooser_ = std::make_unique<juce::FileChooser>(
        saveAs ? tr("다른 이름으로 저장") : tr("프로젝트 저장 위치 선택"), initial, "*", true, false, this);
    saveChooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
        [safe = juce::Component::SafePointer(this), folder, generation = source.generation,
            completion = std::move(completion)](const juce::FileChooser& chooser) mutable {
            if (!safe) return;

            const auto destination = chooser.getResult();
            safe->saveChooser_.reset();
            if (destination == juce::File {} || safe->controller_.folder() != folder
                || safe->controller_.snapshot().generation != generation) return;

            safe->controller_.saveAs(destination, std::move(completion));
        });
}

void Workspace::choosePackDestination()
{
    chooser_ = std::make_unique<juce::FileChooser>(tr("휴대용 프로젝트를 저장할 상위 폴더"), controller_.folder().getParentDirectory());
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
        [safe = juce::Component::SafePointer(this)](const juce::FileChooser& chooser) {
            if (!safe || !chooser.getResult().isDirectory()) return;

            const auto name = safe->controller_.folder().getFileName() + " Pack";
            safe->controller_.packProject(chooser.getResult().getNonexistentChildFile(name, {}, false));
        });
}

void Workspace::showMissingMedia()
{
    if (controller_.missingMedia())
        showTool(createMediaRepairPanel(controller_), nullptr, tr("누락 미디어 재연결"));
}

bool Workspace::playComputerKey(const juce::KeyPress& key)
{
    if (!controlBar_.computerKeysEnabled() || !controller_.performanceKeyboardAvailable() || key.getModifiers().isAnyModifierKeyDown())
        return false;

    constexpr std::string_view keys = "AWSEDFTGYHUJK";
    const auto code = juce::CharacterFunctions::toUpperCase(static_cast<juce::juce_wchar>(key.getKeyCode()));
    if (code > 127) return false;

    const auto found = keys.find(static_cast<char>(code));
    if (found == std::string_view::npos) return false;

    const auto pitch = 60 + static_cast<int>(found);
    if (computerNotes_.emplace(static_cast<int>(code), pitch).second)
        controller_.sendKeyboardNote(pitch, 0.8f, true, KeyboardSource::computer);

    return true;
}

void Workspace::releaseComputerKeys()
{
    if (computerNotes_.empty()) return;

    controller_.releaseKeyboardNotes(KeyboardSource::computer);
    computerNotes_.clear();
}

juce::String Workspace::shortcutLabel(ShortcutAction action) const
{
    const auto key = shortcuts_.keyFor(action);
    return key.isValid() ? key.getTextDescriptionWithIcons() : juce::String {};
}

void Workspace::showShortcutSettings()
{
    showTool(createShortcutSettingsPanel(shortcuts_, [this] {
        auto* settings = preferences_.getUserSettings();
        shortcuts_.save(*settings);
        settings->saveIfNeeded();
        controlBar_.showShortcutHints(shortcuts_);
    }), nullptr, tr("단축키 설정"));
}

void Workspace::movePlayheadByBars(int offset)
{
    if (controller_.inputActive() || controller_.automationRecording()) return;

    const auto source = controller_.snapshot();
    const auto position = project::ticksAtSeconds(*source.project, controller_.positionSeconds());
    if (!position) return;

    auto target = *position;
    for (int step = 0; step < std::abs(offset); ++step) {
        const auto bar = project::barAt(*source.project, target);
        if (!bar) return;

        if (offset < 0 && bar->start.value == 0) {
            target = {};
            break;
        }

        const project::Ticks adjacent { offset < 0 ? bar->start.value - 1 : bar->start.value + bar->length.value };
        const auto destination = project::barAt(*source.project, adjacent);
        if (!destination) return;

        target.value = destination->start.value + std::min(target.value - bar->start.value, destination->length.value - 1);
    }
    controller_.seek(project::secondsAtTicks(*source.project, target));
}

void Workspace::bounceSelectedTrack()
{
    if (controller_.busy() || controller_.inputActive() || controller_.editingLocked()) return;

    const auto source = controller_.snapshot();
    const auto id = timeline_.selectedTrack();
    const auto track = source.project->tracks.find(id);
    if (track == source.project->tracks.end() || track->second.kind == project::TrackKind::bus || track->second.frozen) return;

    controller_.bounceTracks({ id }, false, [safe = juce::Component::SafePointer(this)](project::Id clip) {
        if (!safe) return;

        safe->timeline_.selectClip(std::move(clip));
        safe->openDetail(DetailTab::clip);
    });
}

void Workspace::runShortcut(ShortcutAction action)
{
    if (controlBar_.performShortcut(action)) return;

    using Action = ShortcutAction;
    const bool available = !controller_.busy() && !controller_.editingLocked() && !controller_.inputActive();
    const auto click = [](juce::TextButton& button) {
        if (button.isEnabled() && button.onClick) button.onClick();
    };
    switch (action) {
        case Action::rewind: movePlayheadByBars(-1); break;
        case Action::forward: movePlayheadByBars(1); break;
        case Action::fastRewind: movePlayheadByBars(-8); break;
        case Action::fastForward: movePlayheadByBars(8); break;
        case Action::goToLeftLocator:
        case Action::goToRightLocator:
            if (const auto loop = controller_.playbackLoop()) {
                const auto tick = action == Action::goToLeftLocator ? loop->begin : loop->end;
                controller_.seek(project::secondsAtTicks(*controller_.snapshot().project, tick));
            }
            break;
        case Action::addMarker:
        case Action::addMarkerExact:
            if (available)
                createMarkerAtPlayhead(controller_, juce::Uuid().toString().toStdString(), tr("마커").toStdString(), action == Action::addMarker);
            break;
        case Action::previousMarker:
        case Action::nextMarker: goToAdjacentMarker(controller_, action == Action::nextMarker); break;
        case Action::newProject: if (available) showProjectTemplates(); break;
        case Action::newEmptyProject: if (available) controller_.createProject(); break;
        case Action::openProject: if (controller_.projectOpeningAvailable()) chooseOpenProject(); break;
        case Action::save: click(save_); break;
        case Action::saveAs: chooseSaveDestination(true); break;
        case Action::importAudio: click(import_); break;
        case Action::bounce: click(render_); break;
        case Action::undo: click(undo_); break;
        case Action::redo: click(redo_); break;
        case Action::newAudioTrack: if (available) controller_.addAudioTrack(); break;
        case Action::newInstrumentTrack: if (available) controller_.addMidiTrack(); break;
        case Action::browser:
            showSidebar(sidebarView_ == SidebarView::browser ? SidebarView::none : SidebarView::browser);
            break;
        case Action::browserSearch:
            showSidebar(SidebarView::browser);
            browser_->focusSearch();
            break;
        case Action::mixer:
        case Action::pianoRoll:
        case Action::showAutomation: {
            auto& button = action == Action::mixer ? mixer_ : action == Action::pianoRoll ? piano_ : automation_;
            if (!button.isEnabled()) break;

            const auto* clip = dynamic_cast<const ClipDetail*>(tool_.get());
            const bool showingPianoRoll = action == Action::pianoRoll && clip && clip->isMidiEditor() && clip->hasKeyboardFocus(true);
            if ((activeTab_ == &button || showingPianoRoll) && detailHeight_ >= dockHeaderHeight) {
                detailDismissed_ = true;
                closeTool();
                timeline_.grabKeyboardFocus();
            } else if (action == Action::pianoRoll && controller_.snapshot().project->midiClips.contains(timeline_.selectedClip())) {
                showDetail(clipTab_);
                if (auto* detail = dynamic_cast<ClipDetail*>(tool_.get())) detail->focusEditor();
            } else {
                click(button);
            }
            break;
        }
        case Action::assistant: click(assistantButton_); break;
        case Action::shortcutSettings: showShortcutSettings(); break;
        case Action::commandPalette: openCommandPalette(); break;
        case Action::sourceControl: showSidebar(sidebarView_ == SidebarView::sourceControl ? SidebarView::none : SidebarView::sourceControl); break;
        case Action::sidebar: showSidebar(sidebarView_ == SidebarView::none ? lastSidebarView_ : SidebarView::none); break;
        case Action::detail: toggleDetail(); break;
        case Action::switchDetail: showDetail(activeTab_ == &clipTab_ ? plugins_ : clipTab_); break;
        case Action::zoomIn: timeline_.zoomBy(1.25); break;
        case Action::zoomOut: timeline_.zoomBy(0.8); break;
        case Action::resetZoom: timeline_.zoomBy(90.0 / timeline_.zoom()); break;
        default: break;
    }
}

bool Workspace::keyPressed(const juce::KeyPress& key)
{
    const auto action = shortcuts_.actionFor(key);
    if (dynamic_cast<const juce::TextEditor*>(juce::Component::getCurrentlyFocusedComponent()) != nullptr) {
        const auto modifiers = key.getModifiers();
        const bool appCommand = action == ShortcutAction::commandPalette || action == ShortcutAction::sourceControl
            || action == ShortcutAction::sidebar;
        if (!appCommand || (!modifiers.isCommandDown() && !modifiers.isCtrlDown())) return false;
    }

    if (playComputerKey(key)) return true;
    if (key == juce::KeyPress::escapeKey && tool_) {
        detailDismissed_ = true;
        closeTool();
        timeline_.grabKeyboardFocus();
        return true;
    }

    if (!action) return false;

    runShortcut(*action);
    return true;
}

void Workspace::filesDropped(const juce::StringArray& files, int x, int y)
{
    if (files.size() == 1) {
        const auto point = juce::Point<int> { x, y };
        const auto placement = viewport_.getBounds().contains(point)
            ? timeline_.importPlacement(timeline_.getLocalPoint(this, point)) : std::nullopt;
        browser_->noteImported(juce::File(files[0]));
        controller_.importFile(juce::File(files[0]), placement);
    }
    else juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon, juce::String::fromUTF8("오디오 가져오기"), juce::String::fromUTF8("파일을 하나씩 가져와주세요."));
}

}
