#include "Workspace.h"
#include "WorkspaceColours.h"
#include "AudioInputPanel.h"
#include "InputPanel.h"
#include "MidiInputPanel.h"
#include "PianoRollPanel.h"
#include "PluginLatencyPanel.h"
#include "AutomationPanel.h"
#include "RoutingPanel.h"
#include "MixerPanel.h"
#include "MarkerPanel.h"
#include "TakePanel.h"
#include "RecoveryPanel.h"
#include "RenderPanel.h"

#include <cmath>

namespace ayotbi::desktop {
namespace {

using namespace workspaceColours;

juce::String tr(const char* value) { return juce::String::fromUTF8(value); }

void placeControls(juce::Rectangle<int> area, std::initializer_list<std::pair<juce::Component*, int>> controls)
{
    int total = 0;
    for (const auto& [control, width] : controls)
        if (control->isVisible()) total += width;

    if (total == 0) return;

    const auto width = std::min(total, area.getWidth());
    int offset = 0;
    for (const auto& [control, preferred] : controls) {
        if (!control->isVisible()) continue;

        const auto left = offset * width / total;
        offset += preferred;
        const auto right = offset * width / total;
        control->setBounds(area.getX() + left, area.getY(), std::max(0, right - left - 6), area.getHeight());
    }
}

}

Workspace::Workspace(juce::File folder, bool demo) : controller_(std::move(folder)), timeline_(controller_), sourceControl_(controller_)
{
    setWantsKeyboardFocus(true);
    appearance_.setColour(juce::TextButton::buttonColourId, raised);
    appearance_.setColour(juce::TextButton::buttonOnColourId, accent);
    appearance_.setColour(juce::TextButton::textColourOffId, text);
    appearance_.setColour(juce::TextButton::textColourOnId, accentText);
    appearance_.setColour(juce::ComboBox::backgroundColourId, raised);
    appearance_.setColour(juce::ComboBox::outlineColourId, separator);
    appearance_.setColour(juce::TextEditor::backgroundColourId, raised);
    appearance_.setColour(juce::TextEditor::outlineColourId, separator);
    appearance_.setColour(juce::TextEditor::focusedOutlineColourId, accent);
    appearance_.setColour(juce::Slider::thumbColourId, accent);
    appearance_.setColour(juce::ScrollBar::thumbColourId, juce::Colour(0xff5b656e));
    appearance_.setColour(juce::ListBox::backgroundColourId, surface);
    appearance_.setColour(juce::PopupMenu::backgroundColourId, surface);
    appearance_.setColour(juce::PopupMenu::textColourId, text);
    appearance_.setColour(juce::PopupMenu::highlightedBackgroundColourId, raised);
    appearance_.setColour(juce::PopupMenu::highlightedTextColourId, accent);
    setLookAndFeel(&appearance_);
    addAndMakeVisible(menuBar_);
    juce::PropertiesFile::Options preferences;
    preferences.applicationName = "Ayotbi";
    preferences.filenameSuffix = "settings";
    preferences.folderName = "Ayotbi";
    preferences.osxLibrarySubFolder = "Application Support";
    preferences_.setStorageParameters(preferences);
    auto* settings = preferences_.getUserSettings();
    favourites_.addLines(settings->getValue("favouriteSounds"));
    recentProjects_.addLines(settings->getValue("recentProjects"));
    addAndMakeVisible(sourceControl_);
    sourceControl_.onOpenPanel = [this](std::unique_ptr<juce::Component> panel) { showTool(std::move(panel)); };
    sourceControl_.onToggle = [this] {
        if (sourceControl_.desiredWidth() > 44) showLibrary(false);
        resized();
    };

    addAndMakeVisible(libraryPane_);
    libraryPane_.addAndMakeVisible(libraryTitle_);
    libraryPane_.addAndMakeVisible(import_);
    libraryPane_.addAndMakeVisible(soundFolder_);
    libraryPane_.addAndMakeVisible(soundSearch_);
    libraryPane_.addAndMakeVisible(chooseSoundFolder_);
    libraryPane_.addAndMakeVisible(soundList_);
    libraryPane_.addAndMakeVisible(audition_);
    libraryPane_.addAndMakeVisible(favourite_);
    libraryPane_.addAndMakeVisible(favouritesOnly_);
    libraryPane_.addAndMakeVisible(soundEmpty_);
    soundEmpty_.setColour(juce::Label::textColourId, secondary);
    soundEmpty_.setFont(juce::FontOptions(12.0f));
    soundEmpty_.setJustificationType(juce::Justification::centredTop);
    soundEmpty_.setInterceptsMouseClicks(false, false);
    audition_.onClick = [this] { previewSound(); };
    favourite_.onClick = [this] {
        const auto row = soundList_.getSelectedRow();
        if (row < 0 || row >= getNumRows()) return;

        const auto path = soundResults_[static_cast<std::size_t>(row)].getFullPathName();
        if (favourites_.contains(path)) favourites_.removeString(path);
        else favourites_.add(path);
        preferences_.getUserSettings()->setValue("favouriteSounds", favourites_.joinIntoString("\n"));
        refreshSounds();
    };
    favouritesOnly_.setClickingTogglesState(true);
    favouritesOnly_.onClick = [this] { refreshSounds(); };
    soundList_.setRowHeight(28);
    soundSearch_.setTitle(juce::String::fromUTF8("소리 이름 검색"));
    soundSearch_.setTextToShowWhenEmpty(juce::String::fromUTF8("파일 이름 검색"), juce::Colour(0xffa9b7ca));
    soundSearch_.onTextChange = [this] { refreshSounds(); };
    chooseSoundFolder_.onClick = [this] { chooseSoundFolder(); };
    soundFolder_.setText(juce::String::fromUTF8("오디오 폴더 선택"), juce::dontSendNotification);
    soundFiles_.addChangeListener(this);
    soundScan_.startThread();
    libraryTitle_.setText(juce::String::fromUTF8("소리 탐색"), juce::dontSendNotification);
    libraryTitle_.setFont(juce::FontOptions(15.0f, juce::Font::bold));

    const auto bindTool = [this](juce::TextButton& button, auto create) {
        button.onClick = [this, &button, create] {
            if (activeTab_ == &button) closeTool();
            else showTool(create(), &button);
        };
    };

    const TrackSelection trackSelection { [this] { return timeline_.selectedTrack(); },
        [this](project::Id id) { timeline_.selectTrack(std::move(id)); } };
    bindTool(input_, [this, trackSelection] { return createAudioInputPanel(controller_, trackSelection); });
    bindTool(mixer_, [this, trackSelection] { return createMixerPanel(controller_, trackSelection); });
    bindTool(plugins_, [this, trackSelection] { return createPluginLatencyPanel(controller_, trackSelection); });
    bindTool(automation_, [this] {
        return createAutomationPanel(controller_, [this](project::Id lane) {
            timeline_.showAutomationLane(std::move(lane));
            timeline_.refresh(viewport_.getMaximumVisibleWidth(), viewport_.getMaximumVisibleHeight());
        });
    });
    bindTool(routing_, [this, trackSelection] { return createRoutingPanel(controller_, trackSelection); });
    bindTool(midi_, [this, trackSelection] { return createMidiInputPanel(controller_, trackSelection); });
    bindTool(piano_, [this] { return createPianoRollPanel(controller_, timeline_.selectedClip()); });
    bindTool(markers_, [this] { return createMarkerPanel(controller_); });
    bindTool(takes_, [this] { return createTakePanel(controller_, timeline_); });
    bindTool(render_, [this] { return createRenderPanel(controller_); });
    bindTool(recovery_, [this] { return createRecoveryPanel(controller_); });

    addChildComponent(toolViewport_);
    toolViewport_.setScrollBarsShown(true, true);
    addChildComponent(closeTool_);
    closeTool_.onClick = [this] { closeTool(); timeline_.grabKeyboardFocus(); };
    clipTab_.onClick = [this] {
        if (tool_) closeTool();
        if (!timeline_.selectedClips().empty()) return;

        choosingClip_ = !choosingClip_;
        refreshDockVisibility();
        if (choosingClip_ && clipSelector_.isShowing()) clipSelector_.grabKeyboardFocus();
    };
    for (auto* button : { &play_, &stop_, &record_, &click_ }) addAndMakeVisible(button);
    play_.setTitle(tr("재생"));
    stop_.setTitle(tr("정지"));
    record_.setTitle(tr("녹음"));
    click_.setTitle(tr("메트로놈"));
    play_.setTooltip(tr("재생 / 일시 정지 · Space"));
    stop_.setTooltip(tr("정지"));
    record_.setTooltip(tr("준비한 트랙 녹음"));
    click_.setTooltip(tr("메트로놈"));
    import_.onClick = [this] { chooseAudio(); };
    save_.onClick = [this] { controller_.save(); };
    play_.onClick = [this] { controller_.playPause(); };
    stop_.onClick = [this] { controller_.stop(); };
    record_.onClick = [this] { toggleRecord(); };
    click_.onClick = [this] {
        controller_.setMetronome(controller_.metronome() == MetronomeMode::off ? enabledClickMode_ : MetronomeMode::off);
    };
    undo_.onClick = [this] { controller_.execute(project::Undo {}); };
    redo_.onClick = [this] { controller_.execute(project::Redo {}); };
    demo_.onClick = [this] { controller_.createDemo(); };
    addAndMakeVisible(viewport_); viewport_.setViewedComponent(&timeline_, false);
    viewport_.setScrollBarsShown(true, true);
    viewport_.setScrollOnDragMode(juce::Viewport::ScrollOnDragMode::never);
    for (auto* button : { &split_, &fades_, &erase_, &setClipGain_, &crossfade_ }) addChildComponent(button);
    split_.onClick = [this] { timeline_.splitSelected(); };
    erase_.onClick = [this] { timeline_.deleteSelected(); };
    fades_.onClick = [this] { applyFades(); };
    setClipGain_.onClick = [this] { applyClipGain(); };
    crossfade_.onClick = [this] { applyCrossfade(); };
    crossfade_.setTooltip(juce::String::fromUTF8("같은 트랙에서 겹치는 오디오 클립 두 개를 Shift+클릭으로 선택합니다."));
    addChildComponent(clipGain_);
    clipGain_.setTitle(juce::String::fromUTF8("클립 게인 dB"));
    clipGain_.setInputRestrictions(10, "-0123456789.");
    clipGain_.onReturnKey = [this] { applyClipGain(); };
    for (auto* field : { &fadeIn_, &fadeOut_ }) {
        addChildComponent(field);
        field->setInputRestrictions(10, "0123456789.");
        field->onReturnKey = [this] { applyFades(); };
    }
    fadeIn_.setTitle(juce::String::fromUTF8("페이드 인 밀리초")); fadeOut_.setTitle(juce::String::fromUTF8("페이드 아웃 밀리초"));
    for (auto* label : { &clipInfo_, &fadeInLabel_, &fadeOutLabel_, &clipGainLabel_ }) {
        addChildComponent(label);
        label->setColour(juce::Label::textColourId, secondary);
        label->setFont(juce::Font(juce::FontOptions(12.0f)));
    }
    clipGainLabel_.setText(juce::String::fromUTF8("클립 dB"), juce::dontSendNotification);
    fadeInLabel_.setText(juce::String::fromUTF8("인 (ms)"), juce::dontSendNotification);
    fadeOutLabel_.setText(juce::String::fromUTF8("아웃 (ms)"), juce::dontSendNotification);
    addChildComponent(clipSelector_);
    clipSelector_.setTitle(tr("편집할 클립"));
    clipSelector_.setTextWhenNothingSelected(juce::String::fromUTF8("편집할 클립 선택"));
    clipSelector_.onChange = [this] {
        const int index = clipSelector_.getSelectedItemIndex();
        if (index >= 0 && index < static_cast<int>(clipOptions_.size())) timeline_.selectClip(clipOptions_[static_cast<std::size_t>(index)]);
    };
    timeline_.onMidiEdit = [this](project::Id id) {
        showTool(createPianoRollPanel(controller_, std::move(id)), &piano_);
    };
    timeline_.onTrackInput = [this](const project::Id& id, bool monitor) { selectInputTrack(id, monitor); };
    timeline_.onSelection = [this] { refreshClipInspector(); };
    addAndMakeVisible(status_);
    status_.setColour(juce::Label::textColourId, secondary);
    status_.setFont(juce::FontOptions(12.0f));
    addAndMakeVisible(projectTitle_);
    projectTitle_.setFont(juce::FontOptions(19.0f, juce::Font::bold));
    projectTitle_.setMinimumHorizontalScale(0.8f);
    projectTitle_.setColour(juce::Label::textColourId, text);
    controller_.onChange = [this] { refresh(); };
    showLibrary(true);
    setSize(defaultWidth, defaultHeight);
    refreshSoundLibraryState();
    refresh();
    startTimerHz(30);
    if (controller_.folder().getChildFile("project.json").existsAsFile()) controller_.open(controller_.folder());
    else if (demo) controller_.createDemo();
}

Workspace::~Workspace()
{
    stopTimer();
    soundFiles_.removeChangeListener(this);
    soundFiles_.clear();
    soundScan_.stopThread(1000);
    soundList_.setModel(nullptr);
    controller_.onChange = {};
    toolViewport_.setViewedComponent(nullptr, false);
    viewport_.setViewedComponent(nullptr, false);
    setLookAndFeel(nullptr);
}

void Workspace::showLibrary(bool visible)
{
    libraryVisible_ = visible;
    if (!visible) controller_.stopPreview();
    if (visible) sourceControl_.setExpanded(false);
    libraryPane_.setVisible(visible);
    resized();
    repaint();
}

void Workspace::showTool(std::unique_ptr<juce::Component> component, juce::TextButton* tab)
{
    if (activeTab_ == &automation_ && tab != &automation_) {
        timeline_.showAutomationLane({});
        timeline_.refresh(viewport_.getMaximumVisibleWidth(), viewport_.getMaximumVisibleHeight());
    }
    toolViewport_.setViewedComponent(nullptr, false);

    activeTab_ = tab;

    tool_ = std::move(component);
    toolGeneration_ = controller_.snapshot().generation;
    toolViewport_.setViewedComponent(tool_.get(), false);
    toolViewport_.setViewPosition(0, 0);
    toolViewport_.setVisible(true);
    closeTool_.setVisible(true);
    refreshDockVisibility();
    resized();
    repaint();
}

void Workspace::closeTool()
{
    if (activeTab_ == &render_) controller_.stopPreview();
    if (activeTab_ == &automation_) {
        timeline_.showAutomationLane({});
        timeline_.refresh(viewport_.getMaximumVisibleWidth(), viewport_.getMaximumVisibleHeight());
    }
    toolViewport_.setViewedComponent(nullptr, false);
    tool_.reset();

    activeTab_ = nullptr;
    toolViewport_.setVisible(false);
    closeTool_.setVisible(false);
    refreshDockVisibility();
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
            transport.grid = readChoice("grid", transport.grid, project::GridDivision::thirtySecond);
            transport.metronome = readChoice("metronome", transport.metronome, MetronomeMode::recordingOnly);
            transport.countIn = readChoice("countIn", transport.countIn, engine::RecordingCountIn::twoBars);
            const auto begin = static_cast<juce::int64>(saved.getProperty("loopBegin", -1));
            const auto end = static_cast<juce::int64>(saved.getProperty("loopEnd", -1));
            if (begin >= 0 && end > begin)
                transport.loop = PlaybackLoop { { begin }, { end }, static_cast<bool>(saved.getProperty("loopEnabled", false)) };
            transport.punch = static_cast<bool>(saved.getProperty("punch", false));
            zoom = static_cast<double>(saved.getProperty("zoom", zoom));
        }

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
            toolGeneration_ = controller_.snapshot().generation;
        else
            closeTool();
    }

    const bool inputActive = controller_.inputActive();
    const bool editingLocked = inputActive || controller_.automationRecording() || controller_.editingLocked();
    const bool available = !controller_.busy() && !inputActive;
    import_.setEnabled(available && !editingLocked);
    save_.setEnabled(available && !editingLocked);
    for (auto* button : { &mixer_, &piano_, &plugins_, &automation_, &routing_, &render_, &markers_, &takes_ })
        button->setEnabled(!editingLocked);
    undo_.setEnabled(controller_.canUndo() && !editingLocked);
    redo_.setEnabled(controller_.canRedo() && !editingLocked);
    timeline_.setEnabled(!editingLocked);
    grid_.refresh();
    click_.setEnabled(!editingLocked);
    const auto mode = controller_.metronome();
    if (mode != MetronomeMode::off) enabledClickMode_ = mode;
    click_.setToggleState(mode != MetronomeMode::off, juce::dontSendNotification);
    click_.setTooltip(mode == MetronomeMode::recordingOnly ? tr("메트로놈 · 녹음 중") : tr("메트로놈"));
    const auto source = controller_.snapshot();
    if (inputGeneration_ != source.generation) {
        inputGeneration_ = source.generation;
        armedTrack_.clear();
    }
    const auto armed = source.project->tracks.find(armedTrack_);
    if (armed == source.project->tracks.end() || !armed->second.enabled) armedTrack_.clear();
    timeline_.setInputTracks(armedTrack_, controller_.monitoringTrack());

    const auto empty = source.project->tracks.empty();
    demo_.setEnabled(empty && available);
    status_.setText(controller_.status(), juce::dontSendNotification);
    projectTitle_.setText(juce::String::fromUTF8(source.project->name.c_str())
        + (controller_.dirty() && !empty ? tr("  •  미저장") : ""), juce::dontSendNotification);
    timeline_.refresh(viewport_.getMaximumVisibleWidth(), viewport_.getMaximumVisibleHeight());
    refreshClipInspector();
    repaint();
}

void Workspace::timerCallback()
{
    const bool playing = controller_.playing();
    play_.setToggleState(playing, juce::dontSendNotification);
    play_.setTitle(playing ? tr("일시 정지") : tr("재생"));
    record_.setToggleState(controller_.recording(), juce::dontSendNotification);
    record_.setEnabled(controller_.recording() || !controller_.busy());
    timeline_.repaint();
    recovery_.setTooltip(controller_.recoveryStatus());
    audition_.setButtonText(controller_.previewing() ? juce::String::fromUTF8("듣기 정지") : juce::String::fromUTF8("미리 듣기"));
    const bool soundSelected = soundList_.getSelectedRow() >= 0;
    audition_.setEnabled(soundSelected || controller_.previewing());
    favourite_.setEnabled(soundSelected);
}

void Workspace::paint(juce::Graphics& g)
{
    g.fillAll(background);
    g.setColour(surface);
    g.fillRect(getLocalBounds().withHeight(36));
    g.fillRect(getLocalBounds().withTrimmedLeft(viewport_.getX()).withTrimmedTop(36)
        .withBottom(viewport_.getY()));
    if (libraryVisible_) g.fillRect(libraryPane_.getBounds());
    g.fillRect(getLocalBounds().withTrimmedLeft(viewport_.getX()).withTrimmedTop(viewport_.getBottom()));

    g.setColour(separator);
    g.drawHorizontalLine(35, 0, static_cast<float>(getWidth()));
    g.drawHorizontalLine(viewport_.getY() - 1, static_cast<float>(viewport_.getX()), static_cast<float>(getWidth()));
    g.drawHorizontalLine(viewport_.getBottom(), static_cast<float>(viewport_.getX()), static_cast<float>(getWidth()));
    if (libraryVisible_)
        g.drawVerticalLine(libraryPane_.getRight() - 1, static_cast<float>(libraryPane_.getY()), static_cast<float>(getHeight()));
}

void Workspace::resized()
{
    auto bounds = getLocalBounds();
    layoutMenuBar(bounds.removeFromTop(36));
    sourceControl_.setBounds(bounds.removeFromLeft(sourceControl_.desiredWidth()));
    const auto libraryArea = bounds.removeFromLeft(libraryVisible_ ? 216 : 0);
    libraryPane_.setBounds(libraryArea);
    libraryTitle_.setBounds(14, 12, 188, 26);
    soundSearch_.setBounds(14, 47, 188, 30);
    chooseSoundFolder_.setBounds(14, 86, 94, 27);
    favouritesOnly_.setBounds(114, 86, 88, 27);
    soundFolder_.setBounds(14, 118, 188, 22);

    auto library = libraryPane_.getLocalBounds().reduced(14, 12).withTrimmedTop(133);
    import_.setBounds(library.removeFromBottom(32));
    library.removeFromBottom(8);
    placeControls(library.removeFromBottom(28), { { &audition_, 100 }, { &favourite_, 94 } });
    library.removeFromBottom(8);
    soundList_.setBounds(library);
    soundEmpty_.setBounds(library.reduced(6, 22));

    layoutTransport(bounds);
    layoutDock(bounds);
    viewport_.setBounds(bounds);
    timeline_.refresh(viewport_.getMaximumVisibleWidth(), viewport_.getMaximumVisibleHeight());
}

void Workspace::layoutMenuBar(juce::Rectangle<int> area)
{
    projectTitle_.setBounds(area.removeFromRight(area.getWidth() / 3).reduced(12, 0));
    menuBar_.setBounds(area);
}

void Workspace::layoutTransport(juce::Rectangle<int>& area)
{
    auto row = area.removeFromTop(46).reduced(12, 7);
    placeControls(row, { { &play_, 44 }, { &stop_, 44 }, { &record_, 44 }, { &click_, 44 } });
}

void Workspace::layoutDock(juce::Rectangle<int>& area)
{
    auto footer = area.removeFromBottom(28).reduced(12, 0);
    if (closeTool_.isVisible()) closeTool_.setBounds(footer.removeFromRight(96).reduced(0, 2));
    status_.setBounds(footer);

    if (tool_) {
        const auto height = std::min(tool_->getHeight() + 16, area.getHeight() * 51 / 100);
        toolViewport_.setBounds(area.removeFromBottom(height));
    } else if (clipSelector_.isVisible()) {
        if (clipGain_.isVisible()) {
            placeControls(area.removeFromBottom(34).reduced(12, 3), { { &clipGainLabel_, 63 }, { &clipGain_, 66 },
                { &setClipGain_, 90 }, { &fadeInLabel_, 61 }, { &fadeIn_, 68 }, { &fadeOutLabel_, 65 }, { &fadeOut_, 68 },
                { &fades_, 100 } });
        }
        placeControls(area.removeFromBottom(34).reduced(12, 3), { { &clipSelector_, 215 }, { &clipInfo_, 195 },
            { &split_, 127 }, { &crossfade_, 106 }, { &erase_, 84 } });
    }
}

void Workspace::refreshClipInspector()
{
    const auto snapshot = controller_.snapshot();
    const auto& project = *snapshot.project;
    clipSelector_.clear(juce::dontSendNotification);
    clipOptions_.clear();
    const auto addClipOption = [&](const project::Id& id, const auto& clip) {
        clipOptions_.push_back(id);
        const int option = static_cast<int>(clipOptions_.size());
        clipSelector_.addItem(juce::String(project.tracks.at(clip.trackId).name) + " @ "
            + juce::String(project::secondsAtTicks(project, clip.position), 3) + " s", option);
        if (id == timeline_.selectedClip()) clipSelector_.setSelectedId(option, juce::dontSendNotification);
    };
    for (const auto& [id, clip] : project.audioClips) addClipOption(id, clip);
    for (const auto& [id, clip] : project.midiClips) addClipOption(id, clip);

    const bool editable = !controller_.inputActive() && !controller_.automationRecording() && !controller_.editingLocked();
    const auto& selectedClips = timeline_.selectedClips();
    if (clipOptions_.empty() || !selectedClips.empty()) choosingClip_ = false;
    clipTab_.setEnabled(!clipOptions_.empty());
    refreshDockVisibility();
    crossfade_.setEnabled(editable && selectedClips.size() == 2 && std::all_of(selectedClips.begin(), selectedClips.end(),
        [&](const auto& id) { return project.audioClips.contains(id); }));
    const bool gainEditable = editable && selectedClips.size() == 1 && project.audioClips.contains(timeline_.selectedClip());
    clipGain_.setEnabled(gainEditable);
    setClipGain_.setEnabled(gainEditable);

    if (selectedClips.size() > 1) {
        clipGain_.clear();
        clipInfo_.setText(juce::String(static_cast<int>(timeline_.selectedClips().size()))
            + juce::String::fromUTF8("개 클립 선택 · 오른쪽 클릭으로 편집"), juce::dontSendNotification);
        split_.setEnabled(false);
        erase_.setEnabled(editable);
        fades_.setEnabled(false);
        fadeIn_.setEnabled(false);
        fadeOut_.setEnabled(false);
        shownClip_.reset();
        shownId_.clear();
        return;
    }

    const auto selected = project.audioClips.find(timeline_.selectedClip());
    const bool enabled = selected != project.audioClips.end();
    const auto midi = project.midiClips.find(timeline_.selectedClip());
    const bool hasSelection = enabled || midi != project.midiClips.end();
    split_.setEnabled(editable && hasSelection);
    erase_.setEnabled(editable && hasSelection);
    fades_.setEnabled(editable && enabled);
    fadeIn_.setEnabled(editable && enabled);
    fadeOut_.setEnabled(editable && enabled);
    if (!enabled) {
        clipGain_.clear();
        const auto hint = midi != project.midiClips.end()
            ? juce::String::fromUTF8("미디 클립 · 길이 ") + juce::String(static_cast<double>(midi->second.length.value) / project.ticksPerQuarter, 2)
                + juce::String::fromUTF8("박 · 양쪽 끝 드래그로 트림")
            : juce::String::fromUTF8("눈금 클릭으로 재생 위치 이동 · 클립 드래그로 편집");
        clipInfo_.setText(hint, juce::dontSendNotification);
        shownClip_.reset();
        shownId_.clear();
        return;
    }
    const auto& clip = selected->second;
    const auto& asset = snapshot.project->assets.at(clip.assetHash);
    clipInfo_.setText(juce::String::fromUTF8("시작 ") + juce::String(project::secondsAtTicks(*snapshot.project, clip.position), 3)
        + juce::String::fromUTF8("초 · 길이 ") + juce::String(static_cast<double>(clip.sourceLength.value) / asset.sampleRateHz, 3)
        + juce::String::fromUTF8("초"), juce::dontSendNotification);
    if (!shownClip_ || *shownClip_ != clip || shownId_ != selected->first) {
        clipGain_.setText(juce::String(clip.gainDb, 2), false);
        fadeIn_.setText(juce::String(static_cast<double>(clip.fadeIn.value) / asset.sampleRateHz * 1000, 2), false);
        fadeOut_.setText(juce::String(static_cast<double>(clip.fadeOut.value) / asset.sampleRateHz * 1000, 2), false);
        shownClip_ = clip; shownId_ = selected->first;
    }
}

void Workspace::refreshDockVisibility()
{
    const auto& selection = timeline_.selectedClips();
    const auto source = controller_.snapshot();
    const bool showInspector = !tool_ && !selection.empty();
    const bool showSelector = !tool_ && (showInspector || choosingClip_);
    const bool showAudioControls = showInspector && selection.size() == 1
        && source.project->audioClips.contains(timeline_.selectedClip());
    const bool showCrossfade = showInspector && selection.size() == 2
        && std::all_of(selection.begin(), selection.end(), [&](const auto& id) { return source.project->audioClips.contains(id); });
    const bool changed = clipSelector_.isVisible() != showSelector || clipGain_.isVisible() != showAudioControls
        || split_.isVisible() != (showInspector && selection.size() == 1) || crossfade_.isVisible() != showCrossfade;

    clipSelector_.setVisible(showSelector);
    for (auto* control : std::initializer_list<juce::Component*> { &clipInfo_, &erase_ })
        control->setVisible(showInspector);
    split_.setVisible(showInspector && selection.size() == 1);
    crossfade_.setVisible(showCrossfade);
    for (auto* control : std::initializer_list<juce::Component*> { &clipGainLabel_, &clipGain_, &setClipGain_,
        &fadeInLabel_, &fadeIn_, &fadeOutLabel_, &fadeOut_, &fades_ })
        control->setVisible(showAudioControls);

    if (changed) {
        resized();
        repaint();
    }
}

void Workspace::applyClipGain()
{
    const auto input = clipGain_.getText().trim();
    const auto digits = input.startsWithChar('-') ? input.substring(1) : input;
    if (digits.removeCharacters(".").isEmpty() || !digits.containsOnly("0123456789.")
        || digits.indexOfChar('.') != digits.lastIndexOfChar('.')) {
        status_.setText(juce::String::fromUTF8("클립 게인은 -60~+6 dB로 입력해주세요."), juce::dontSendNotification);
        return;
    }

    controller_.editClip(project::GainAudioClip { timeline_.selectedClip(), input.getDoubleValue() }, controller_.snapshot());
}

void Workspace::applyCrossfade()
{
    const auto& selected = timeline_.selectedClips();
    if (selected.size() != 2) return;

    const auto source = controller_.snapshot();
    controller_.applyClipCommands(project::planAudioCrossfade(*source.project, *selected.begin(), *selected.rbegin()), source);
}

void Workspace::applyFades()
{
    const auto snapshot = controller_.snapshot();
    const auto found = snapshot.project->audioClips.find(timeline_.selectedClip());
    if (found == snapshot.project->audioClips.end()) return;
    const auto valid = [](const juce::String& value) {
        return !value.removeCharacters(".").isEmpty() && value.containsOnly("0123456789.")
            && value.indexOfChar('.') == value.lastIndexOfChar('.');
    };
    if (!valid(fadeIn_.getText()) || !valid(fadeOut_.getText())) {
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, juce::String::fromUTF8("페이드 길이"), juce::String::fromUTF8("0 이상의 밀리초 숫자를 입력해주세요."));
        return;
    }
    const auto rate = snapshot.project->assets.at(found->second.assetHash).sampleRateHz;
    controller_.editClip(project::FadeAudioClip { found->first,
        { static_cast<std::int64_t>(std::llround(fadeIn_.getText().getDoubleValue() / 1000 * rate)) },
        { static_cast<std::int64_t>(std::llround(fadeOut_.getText().getDoubleValue() / 1000 * rate)) } }, snapshot);
}

void Workspace::chooseSoundFolder()
{
    chooser_ = std::make_unique<juce::FileChooser>(juce::String::fromUTF8("소리 탐색 폴더"), soundFiles_.getDirectory());
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
        [safe = juce::Component::SafePointer(this)](const juce::FileChooser& chooser) {
            const auto directory = chooser.getResult();
            if (!safe || !directory.isDirectory()) return;

            safe->soundFolder_.setText(directory.getFileName(), juce::dontSendNotification);
            safe->soundFolder_.setTooltip(directory.getFullPathName());
            safe->soundFiles_.setDirectory(directory, false, true);
            safe->refreshSounds();
        });
}

void Workspace::refreshSounds()
{
    const auto search = soundSearch_.getText().trim();
    std::vector<juce::File> matches;
    if (favouritesOnly_.getToggleState()) {
        for (const auto& path : favourites_) {
            if (!juce::File::isAbsolutePath(path)) continue;

            const auto file = juce::File(path);
            if (file.getFileName().containsIgnoreCase(search)) matches.push_back(file);
        }
    } else {
        const auto count = soundFiles_.getNumFiles();
        for (int index = 0; index < count; ++index) {
            const auto file = soundFiles_.getFile(index);
            if (file != juce::File {} && file.getFileName().containsIgnoreCase(search))
                matches.push_back(file);
        }
    }

    if (matches == soundResults_) {
        refreshSoundLibraryState();
        soundList_.repaint();
        return;
    }

    soundResults_ = std::move(matches);
    soundList_.deselectAllRows();
    soundList_.updateContent();
    soundList_.repaint();
    refreshSoundLibraryState();
}

void Workspace::refreshSoundLibraryState()
{
    soundEmpty_.setVisible(soundResults_.empty());
    if (!soundResults_.empty()) return;

    auto message = tr("폴더를 열어 소리를 찾아보세요.");
    if (favouritesOnly_.getToggleState()) message = tr("표시할 즐겨찾기가 없습니다.");
    else if (soundFiles_.isStillLoading()) message = tr("오디오 파일을 찾는 중…");
    else if (soundFiles_.getDirectory().isDirectory()) message = tr("표시할 오디오 파일이 없습니다.");
    soundEmpty_.setText(message, juce::dontSendNotification);
}

void Workspace::changeListenerCallback(juce::ChangeBroadcaster*)
{
    refreshSounds();
}

int Workspace::getNumRows()
{
    return static_cast<int>(soundResults_.size());
}

juce::String Workspace::getNameForRow(int row)
{
    if (row < 0 || row >= getNumRows()) return {};

    const auto& file = soundResults_[static_cast<std::size_t>(row)];
    return (favourites_.contains(file.getFullPathName()) ? juce::String::fromUTF8("★ ") : juce::String()) + file.getFileName();
}

void Workspace::paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected)
{
    if (selected) g.fillAll(juce::Colour(0xff29453f));

    g.setColour(juce::Colour(0xffdce3ed));
    g.setFont(juce::FontOptions(13.0f));
    g.drawFittedText(getNameForRow(row), 6, 0, std::max(0, width - 12), height, juce::Justification::centredLeft, 1);
}

void Workspace::listBoxItemDoubleClicked(int row, const juce::MouseEvent&)
{
    insertSound(row);
}

void Workspace::returnKeyPressed(int row)
{
    insertSound(row);
}

void Workspace::insertSound(int row)
{
    if (row < 0 || row >= getNumRows()) return;

    const auto source = controller_.snapshot();
    const auto position = project::ticksAtSeconds(*source.project, std::max(0.0, controller_.positionSeconds()));
    if (!position) return;

    auto target = timeline_.selectedTrack();
    const auto track = source.project->tracks.find(target);
    if (track == source.project->tracks.end() || track->second.kind != project::TrackKind::audio) target.clear();

    controller_.importFile(soundResults_[static_cast<std::size_t>(row)],
        DesktopController::ImportPlacement { target, project::snapTicks(*position, controller_.snapStep()) });
}

void Workspace::chooseAudio()
{
    chooser_ = std::make_unique<juce::FileChooser>(juce::String::fromUTF8("오디오 파일 가져오기"), juce::File {}, "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safe = juce::Component::SafePointer(this)](const juce::FileChooser& chooser) {
            if (safe && chooser.getResult().existsAsFile()) safe->controller_.importFile(chooser.getResult());
        });
}

void Workspace::previewSound()
{
    if (controller_.previewing()) {
        controller_.stopPreview();
        return;
    }

    const auto row = soundList_.getSelectedRow();
    if (row < 0 || row >= getNumRows()) return;

    controller_.previewAudio(soundResults_[static_cast<std::size_t>(row)]);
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
    const auto addButton = [&](juce::TextButton& button, bool checked = false) {
        menu.addItem(button.getButtonText(), button.isEnabled(), checked,
            [target = juce::Component::SafePointer(&button)] {
                if (target && target->isEnabled() && target->onClick) target->onClick();
            });
    };
    const bool available = !controller_.busy() && !controller_.editingLocked() && !controller_.inputActive();
    const auto source = controller_.snapshot();
    switch (index) {
        case 0: {
            add(tr("새 프로젝트"), [](Workspace& w) { w.controller_.createProject(); }, available);
            add(tr("프로젝트 열기…"), [](Workspace& w) { w.chooseOpenProject(); }, available);
            juce::PopupMenu recent;
            for (const auto& path : recentProjects_) {
                if (!juce::File::isAbsolutePath(path)) continue;

                const auto folder = juce::File(path);
                recent.addItem(folder.getFileName(), available && folder.getChildFile("project.json").existsAsFile(),
                    false, [safe, folder] { if (safe) safe->openProject(folder); });
            }
            menu.addSubMenu(tr("최근 프로젝트"), recent, recent.getNumItems() > 0);
            menu.addSeparator();
            addButton(save_);
            addButton(import_);
            addButton(render_, activeTab_ == &render_);
            addButton(recovery_, activeTab_ == &recovery_);
            addButton(demo_);
            break;
        }
        case 1:
            addButton(undo_);
            addButton(redo_);
            menu.addSeparator();
            addButton(clipTab_, clipSelector_.isVisible());
            addButton(split_);
            addButton(crossfade_);
            addButton(erase_);
            break;
        case 2: {
            add(tr("처음으로 이동"), [](Workspace& w) { w.controller_.seek(0); }, !controller_.inputActive());
            add(tr("루프"), [](Workspace& w) { w.controller_.togglePlaybackLoop(); }, available,
                controller_.playbackLoop().value_or(PlaybackLoop {}).enabled);
            add(tr("펀치 녹음"), [](Workspace& w) { w.controller_.togglePunchRecording(); }, available,
                controller_.punchRange().has_value());
            menu.addSeparator();
            add(tr("템포…"), [](Workspace& w) { w.showTempoEditor(); }, available);
            juce::PopupMenu meter;
            for (const auto& [beats, unit] : { std::pair { 3, 4 }, std::pair { 4, 4 }, std::pair { 6, 8 } }) {
                const auto& current = source.project->timeSignatures.front();
                meter.addItem(juce::String(beats) + "/" + juce::String(unit), available,
                    current.numerator == beats && current.denominator == unit, [safe, beats, unit] {
                        if (!safe || safe->controller_.busy() || safe->controller_.inputActive() || safe->controller_.editingLocked()) return;

                        auto plan = project::planMeterEdit(*safe->controller_.snapshot().project, beats, unit);
                        if (auto* edit = std::get_if<project::Apply>(&plan)) safe->controller_.execute(std::move(*edit));
                    });
            }
            menu.addSubMenu(tr("박자"), meter);
            juce::PopupMenu snap;
            for (int i = 0; i < grid_.getNumItems(); ++i) {
                const auto division = static_cast<project::GridDivision>(grid_.getItemId(i));
                snap.addItem(grid_.getItemText(i), available && project::gridStep(*source.project, division).has_value(),
                    controller_.gridDivision() == division,
                    [safe, division] { if (safe && !safe->controller_.inputActive()) safe->controller_.setGridDivision(division); });
            }
            menu.addSubMenu(tr("스냅 격자"), snap);
            juce::PopupMenu clickModes;
            for (const auto& [mode, label] : { std::pair { MetronomeMode::off, "끄기" },
                     { MetronomeMode::playbackAndRecording, "재생 및 녹음 중" }, { MetronomeMode::recordingOnly, "녹음 중에만" } }) {
                clickModes.addItem(tr(label), available, mode == controller_.metronome(),
                    [safe, mode] { if (safe) safe->controller_.setMetronome(mode); });
            }
            menu.addSubMenu(tr("메트로놈"), clickModes);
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
            add(tr("소리 탐색"), [](Workspace& w) { w.showLibrary(!w.libraryVisible_); }, true, libraryVisible_);
            add(tr("소스 제어"), [](Workspace& w) { w.sourceControl_.toggle(); }, true, sourceControl_.desiredWidth() > 44);
            add(tr("패널 닫기"), [](Workspace& w) { w.closeTool(); }, tool_ != nullptr);
            menu.addSeparator();
            add(tr("확대"), [](Workspace& w) { w.timeline_.setZoom(w.timeline_.zoom() * 1.25); w.refresh(); });
            add(tr("축소"), [](Workspace& w) { w.timeline_.setZoom(w.timeline_.zoom() / 1.25); w.refresh(); });
            add(tr("기본 배율"), [](Workspace& w) { w.timeline_.setZoom(90); w.refresh(); });
            break;
        case 4:
            add(tr("오디오 트랙 추가"), [](Workspace& w) { w.controller_.addAudioTrack(); }, available);
            add(tr("MIDI 트랙 추가"), [](Workspace& w) { w.controller_.addMidiTrack(); }, available);
            menu.addSeparator();
            addButton(input_, activeTab_ == &input_);
            addButton(midi_, activeTab_ == &midi_);
            addButton(routing_, activeTab_ == &routing_);
            addButton(takes_, activeTab_ == &takes_);
            break;
        case 5:
            for (auto* panel : { &mixer_, &plugins_, &piano_, &automation_, &markers_ }) addButton(*panel, activeTab_ == panel);
            break;
        default: break;
    }
    return menu;
}

void Workspace::selectInputTrack(const project::Id& id, bool monitor)
{
    if (monitor && controller_.monitoringTrack() == id && !controller_.recording()) {
        controller_.stopInput();
        return;
    }
    if (controller_.inputActive() || controller_.busy() || controller_.editingLocked()) return;

    const auto source = controller_.snapshot();
    const auto track = source.project->tracks.find(id);
    if (track == source.project->tracks.end() || track->second.kind == project::TrackKind::bus || !track->second.enabled) return;

    const bool midi = track->second.kind == project::TrackKind::midi;
    auto& tab = midi ? midi_ : input_;
    if (!monitor && armedTrack_ == id) {
        armedTrack_.clear();
        timeline_.setInputTracks(armedTrack_, controller_.monitoringTrack());
        status_.setText(tr("녹음 준비 해제"), juce::dontSendNotification);
        return;
    }

    timeline_.selectTrack(id);
    if (activeTab_ != &tab) tab.onClick();
    auto* panel = dynamic_cast<InputPanel*>(tool_.get());
    if (!panel || !panel->selectInputTrack(id)) return;

    if (monitor) {
        if (panel->canStartInput()) panel->beginInput(false);
        else status_.setText(tr("입력 장치와 트랙을 설정한 뒤 I를 다시 누르세요."), juce::dontSendNotification);
        return;
    }

    armedTrack_ = id;
    timeline_.setInputTracks(armedTrack_, controller_.monitoringTrack());
    status_.setText(juce::String::fromUTF8(track->second.name.c_str()) + tr(" · 녹음 준비"), juce::dontSendNotification);
}

void Workspace::toggleRecord()
{
    if (controller_.inputActive()) {
        controller_.stopInput();
        return;
    }
    if (controller_.busy() || controller_.editingLocked()) return;

    const auto source = controller_.snapshot();
    const auto track = source.project->tracks.find(armedTrack_);
    if (track == source.project->tracks.end()) {
        status_.setText(tr("트랙의 R을 눌러 녹음 대상을 준비하세요."), juce::dontSendNotification);
        return;
    }

    auto& tab = track->second.kind == project::TrackKind::midi ? midi_ : input_;
    if (activeTab_ != &tab) tab.onClick();
    auto* panel = dynamic_cast<InputPanel*>(tool_.get());
    if (panel && panel->selectInputTrack(armedTrack_) && panel->canStartInput()) {
        panel->beginInput(true);
        return;
    }

    status_.setText(tr("녹음 패널에서 입력 장치를 선택하세요."), juce::dontSendNotification);
}

void Workspace::showTempoEditor()
{
    const auto source = controller_.snapshot();
    auto dialog = std::make_shared<juce::AlertWindow>(tr("템포"), tr("20~300 BPM"), juce::MessageBoxIconType::NoIcon, this);
    dialog->addTextEditor("bpm", juce::String(source.project->tempoMap.front().bpm, 2), "BPM");
    dialog->getTextEditor("bpm")->setInputRestrictions(12, "0123456789.");
    dialog->addButton(tr("적용"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    dialog->addButton(tr("취소"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    dialog->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe = juce::Component::SafePointer(this), dialog, source](int result) {
            if (!safe || result != 1) return;

            const auto value = dialog->getTextEditorContents("bpm").trim();
            if (value.removeCharacters(".").isEmpty() || value.indexOfChar('.') != value.lastIndexOfChar('.')) {
                safe->status_.setText(tr("BPM은 20~300 사이의 숫자를 입력해주세요."), juce::dontSendNotification);
                return;
            }
            safe->controller_.editTempo(value.getDoubleValue(), source);
        }));
}

void Workspace::openProject(const juce::File& folder)
{
    const auto current = controller_.folder().getFullPathName();
    if (controller_.folder().getChildFile("project.json").existsAsFile()) {
        recentProjects_.removeString(current);
        recentProjects_.insert(0, current);
    }

    controller_.open(folder);
}

void Workspace::chooseOpenProject()
{
    chooser_ = std::make_unique<juce::FileChooser>(juce::String::fromUTF8("project.json 열기"), controller_.folder(), "project.json");
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safe = juce::Component::SafePointer(this)](const juce::FileChooser& chooser) {
            if (safe && chooser.getResult().existsAsFile()) safe->openProject(chooser.getResult().getParentDirectory());
        });
}

bool Workspace::keyPressed(const juce::KeyPress& key)
{
    if (key.getModifiers().isCtrlDown() && key.getModifiers().isShiftDown() &&
        juce::CharacterFunctions::toLowerCase(key.getTextCharacter()) == 'g') {
        sourceControl_.toggle();
        return true;
    }

    if (const auto* focused = juce::Component::getCurrentlyFocusedComponent();
        dynamic_cast<const juce::TextEditor*>(focused) != nullptr) return false;

    if (key == juce::KeyPress::escapeKey && tool_) { closeTool(); return true; }
    if (key == juce::KeyPress::escapeKey && choosingClip_) {
        choosingClip_ = false;
        refreshDockVisibility();
        return true;
    }
    if (key == juce::KeyPress::spaceKey) { controller_.playPause(); return true; }
    if (key.getModifiers().isCommandDown()) {
        if (key.getKeyCode() == 'S') { controller_.save(); return true; }
        if (key.getKeyCode() == 'Z') {
            if (key.getModifiers().isShiftDown()) controller_.execute(project::Redo {}); else controller_.execute(project::Undo {});
            return true;
        }
    }
    return false;
}

void Workspace::filesDropped(const juce::StringArray& files, int x, int y)
{
    if (files.size() == 1) {
        const auto point = juce::Point<int> { x, y };
        const auto placement = viewport_.getBounds().contains(point)
            ? timeline_.importPlacement(timeline_.getLocalPoint(this, point)) : std::nullopt;
        controller_.importFile(juce::File(files[0]), placement);
    }
    else juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon, juce::String::fromUTF8("오디오 가져오기"), juce::String::fromUTF8("파일을 하나씩 가져와주세요."));
}

}
