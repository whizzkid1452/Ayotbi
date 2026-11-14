#include "Workspace.h"
#include "AudioInputPanel.h"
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

Workspace::Workspace(juce::File folder, bool demo) : controller_(std::move(folder)), timeline_(controller_), sourceControl_(controller_)
{
    setWantsKeyboardFocus(true);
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

    addAndMakeVisible(library_);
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
    library_.onClick = [this] { showLibrary(!libraryVisible_); };

    const auto bindTool = [this](juce::TextButton& button, auto create) {
        addAndMakeVisible(button);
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

    for (auto* button : { &open_, &save_, &play_, &stop_, &undo_, &redo_, &demo_ }) {
        addAndMakeVisible(button);
        button->setColour(juce::TextButton::buttonColourId, juce::Colour(0xff29343f));
        button->setColour(juce::TextButton::textColourOffId, juce::Colour(0xffdce4ec));
    }
    import_.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff257b72));
    play_.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff257b72));
    import_.onClick = [this] { chooseAudio(); };
    open_.onClick = [this] { showProjectMenu(); };
    open_.setButtonText(juce::String::fromUTF8("프로젝트"));
    open_.setTooltip(juce::String::fromUTF8("새 프로젝트 · 열기 · 최근 프로젝트"));
    save_.onClick = [this] { controller_.save(); };
    play_.onClick = [this] { controller_.playPause(); };
    stop_.onClick = [this] { controller_.stop(); controller_.seek(0); };
    undo_.onClick = [this] { controller_.execute(project::Undo {}); };
    redo_.onClick = [this] { controller_.execute(project::Redo {}); };
    demo_.onClick = [this] { controller_.createDemo(); };
    addAndMakeVisible(viewport_); viewport_.setViewedComponent(&timeline_, false);
    viewport_.setScrollBarsShown(true, true);
    viewport_.setScrollOnDragMode(juce::Viewport::ScrollOnDragMode::never);
    for (auto* button : { &split_, &fades_, &erase_, &setClipGain_, &crossfade_ }) {
        addAndMakeVisible(button);
        button->setColour(juce::TextButton::buttonColourId, juce::Colour(0xff29343f));
    }
    split_.onClick = [this] { timeline_.splitSelected(); };
    erase_.onClick = [this] { timeline_.deleteSelected(); };
    fades_.onClick = [this] { applyFades(); };
    setClipGain_.onClick = [this] { applyClipGain(); };
    crossfade_.onClick = [this] { applyCrossfade(); };
    crossfade_.setTooltip(juce::String::fromUTF8("같은 트랙에서 겹치는 오디오 클립 두 개를 Shift+클릭으로 선택합니다."));
    addAndMakeVisible(clipGain_);
    clipGain_.setTitle(juce::String::fromUTF8("클립 게인 dB"));
    clipGain_.setInputRestrictions(10, "-0123456789.");
    clipGain_.setColour(juce::TextEditor::backgroundColourId, juce::Colour(0xff222b35));
    clipGain_.onReturnKey = [this] { applyClipGain(); };
    for (auto* field : { &fadeIn_, &fadeOut_ }) {
        addAndMakeVisible(field); field->setInputRestrictions(10, "0123456789.");
        field->setColour(juce::TextEditor::backgroundColourId, juce::Colour(0xff222b35));
        field->onReturnKey = [this] { applyFades(); };
    }
    fadeIn_.setTitle(juce::String::fromUTF8("페이드 인 밀리초")); fadeOut_.setTitle(juce::String::fromUTF8("페이드 아웃 밀리초"));
    for (auto* label : { &clipInfo_, &fadeInLabel_, &fadeOutLabel_, &clipGainLabel_ }) {
        addAndMakeVisible(label); label->setColour(juce::Label::textColourId, juce::Colour(0xff9baabd));
        label->setFont(juce::Font(juce::FontOptions(12.0f)));
    }
    clipGainLabel_.setText(juce::String::fromUTF8("클립 dB"), juce::dontSendNotification);
    fadeInLabel_.setText(juce::String::fromUTF8("인 (ms)"), juce::dontSendNotification);
    fadeOutLabel_.setText(juce::String::fromUTF8("아웃 (ms)"), juce::dontSendNotification);
    addAndMakeVisible(clipSelector_); clipSelector_.setTitle(juce::String::fromUTF8("편집할 클립"));
    clipSelector_.setTextWhenNothingSelected(juce::String::fromUTF8("편집할 클립 선택"));
    clipSelector_.onChange = [this] {
        const int index = clipSelector_.getSelectedItemIndex();
        if (index >= 0 && index < static_cast<int>(clipOptions_.size())) timeline_.selectClip(clipOptions_[static_cast<std::size_t>(index)]);
    };
    timeline_.onMidiEdit = [this](project::Id id) {
        showTool(createPianoRollPanel(controller_, std::move(id)), &piano_);
    };
    timeline_.onSelection = [this] { refreshClipInspector(); };
    addAndMakeVisible(tempo_);
    tempo_.setTitle("BPM");
    tempo_.setInputRestrictions(12, "0123456789.");
    tempo_.setSelectAllWhenFocused(true);
    tempo_.onReturnKey = [this] { applyTempo(); };
    tempo_.onEscapeKey = [this] { refreshTempo(); timeline_.grabKeyboardFocus(); };
    tempo_.onFocusLost = [this] { refreshTempo(); };
    addAndMakeVisible(meter_);
    meter_.setTitle(juce::String::fromUTF8("박자"));
    meter_.addItemList({ "3/4", "4/4", "6/8" }, 1);
    meter_.onChange = [this] {
        const auto source = controller_.snapshot();
        const auto choice = meter_.getText();
        auto plan = project::planMeterEdit(*source.project, choice.upToFirstOccurrenceOf("/", false, false).getIntValue(),
            choice.fromLastOccurrenceOf("/", false, false).getIntValue());
        if (auto* change = std::get_if<project::Apply>(&plan)) controller_.execute(std::move(*change));

        refresh();
    };
    addAndMakeVisible(grid_);
    addAndMakeVisible(loop_);
    loop_.setTooltip(juce::String::fromUTF8("타임라인 눈금에서 Shift+드래그로 반복 구간을 지정합니다."));
    loop_.onClick = [this] { controller_.togglePlaybackLoop(); };
    addAndMakeVisible(punch_);
    punch_.setTooltip(juce::String::fromUTF8("눈금에서 Shift+드래그로 범위를 선택한 뒤 펀치를 켭니다."));
    punch_.onClick = [this] { controller_.togglePunchRecording(); };

    addAndMakeVisible(metronome_);
    metronome_.setTitle(juce::String::fromUTF8("메트로놈"));
    metronome_.addItem(juce::String::fromUTF8("클릭 꺼짐"), static_cast<int>(MetronomeMode::off));
    metronome_.addItem(juce::String::fromUTF8("클릭 재생·녹음"), static_cast<int>(MetronomeMode::playbackAndRecording));
    metronome_.addItem(juce::String::fromUTF8("클릭 녹음만"), static_cast<int>(MetronomeMode::recordingOnly));
    metronome_.onChange = [this] { controller_.setMetronome(static_cast<MetronomeMode>(metronome_.getSelectedId())); };

    addAndMakeVisible(countIn_);
    countIn_.setTitle(juce::String::fromUTF8("녹음 카운트인"));
    countIn_.addItem(juce::String::fromUTF8("카운트인 끄기"), static_cast<int>(engine::RecordingCountIn::off));
    countIn_.addItem(juce::String::fromUTF8("카운트인 1마디"), static_cast<int>(engine::RecordingCountIn::oneBar));
    countIn_.addItem(juce::String::fromUTF8("카운트인 2마디"), static_cast<int>(engine::RecordingCountIn::twoBars));
    countIn_.onChange = [this] { controller_.setRecordingCountIn(static_cast<engine::RecordingCountIn>(countIn_.getSelectedId())); };

    addAndMakeVisible(zoom_); zoom_.setRange(24, 240, 1); zoom_.setValue(90);
    zoom_.setSliderStyle(juce::Slider::LinearHorizontal); zoom_.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    zoom_.setTitle(juce::String::fromUTF8("타임라인 확대")); zoom_.onValueChange = [this] { timeline_.setZoom(zoom_.getValue()); refresh(); };
    addAndMakeVisible(status_); status_.setColour(juce::Label::textColourId, juce::Colour(0xff9baabd));
    addAndMakeVisible(position_); position_.setFont(juce::Font(juce::FontOptions(20.0f)));
    position_.setColour(juce::Label::textColourId, juce::Colour(0xffe9eff4));
    controller_.onChange = [this] { refresh(); };
    showLibrary(true);
    setSize(defaultWidth, defaultHeight);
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
    tempo_.onFocusLost = {};
    controller_.onChange = {};
    toolViewport_.setViewedComponent(nullptr, false);
    viewport_.setViewedComponent(nullptr, false);
}

void Workspace::showLibrary(bool visible)
{
    libraryVisible_ = visible;
    if (!visible) controller_.stopPreview();
    if (visible) sourceControl_.setExpanded(false);
    libraryPane_.setVisible(visible);
    library_.setToggleState(visible, juce::dontSendNotification);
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
    if (activeTab_) activeTab_->setToggleState(false, juce::dontSendNotification);

    activeTab_ = tab;
    if (activeTab_) activeTab_->setToggleState(true, juce::dontSendNotification);

    tool_ = std::move(component);
    toolGeneration_ = controller_.snapshot().generation;
    toolViewport_.setViewedComponent(tool_.get(), false);
    toolViewport_.setViewPosition(0, 0);
    toolViewport_.setVisible(true);
    closeTool_.setVisible(true);
    resized();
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
    if (activeTab_) activeTab_->setToggleState(false, juce::dontSendNotification);

    activeTab_ = nullptr;
    toolViewport_.setVisible(false);
    closeTool_.setVisible(false);
    resized();
}

void Workspace::storeProjectPreferences()
{
    if (projectPreferencesKey_.isEmpty() || !controller_.storedDocumentHash()) return;

    const auto transport = controller_.transportSettings();
    juce::DynamicObject::Ptr data = new juce::DynamicObject;
    data->setProperty("schema", 1);
    data->setProperty("zoom", zoom_.getValue());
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
        zoom_.setValue(std::isfinite(zoom) ? zoom : 90.0, juce::dontSendNotification);
        timeline_.setZoom(zoom_.getValue());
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
    import_.setEnabled(available && !editingLocked); open_.setEnabled(available); save_.setEnabled(available && !editingLocked);
    input_.setEnabled(true);
    midi_.setEnabled(true);
    for (auto* button : { &mixer_, &piano_, &plugins_, &automation_, &routing_ })
        button->setEnabled(!editingLocked);
    undo_.setEnabled(controller_.canUndo() && !editingLocked); redo_.setEnabled(controller_.canRedo() && !editingLocked);
    timeline_.setEnabled(!editingLocked);
    tempo_.setEnabled(available && !editingLocked);
    grid_.setEnabled(!editingLocked);
    meter_.setEnabled(available && !editingLocked);
    const auto& meter = controller_.snapshot().project->timeSignatures.front();
    meter_.setText(juce::String(meter.numerator) + "/" + juce::String(meter.denominator), juce::dontSendNotification);
    if (!tempo_.hasKeyboardFocus(true)) refreshTempo();
    grid_.refresh();
    const auto loop = controller_.playbackLoop();
    const bool looping = loop && loop->enabled;
    loop_.setEnabled(available && !editingLocked);
    markers_.setEnabled(available && !editingLocked);
    takes_.setEnabled(available && !editingLocked);
    const bool punching = controller_.punchRange().has_value();
    punch_.setEnabled(available && !editingLocked);
    punch_.setToggleState(punching, juce::dontSendNotification);
    punch_.setButtonText(juce::String::fromUTF8(punching ? "펀치 켜짐" : "펀치 꺼짐"));
    loop_.setToggleState(looping, juce::dontSendNotification);
    loop_.setButtonText(looping ? juce::String::fromUTF8("루프 켜짐") : juce::String::fromUTF8("루프 꺼짐"));
    metronome_.setSelectedId(static_cast<int>(controller_.metronome()), juce::dontSendNotification);
    countIn_.setSelectedId(static_cast<int>(controller_.recordingCountIn()), juce::dontSendNotification);
    metronome_.setEnabled(available && !editingLocked);
    countIn_.setEnabled(available && !editingLocked);
    const auto empty = controller_.snapshot().project->tracks.empty();
    const bool layoutChanged = demo_.isVisible() != empty;
    demo_.setVisible(empty);
    demo_.setEnabled(!controller_.busy());
    if (layoutChanged) resized();
    status_.setText(controller_.status(), juce::dontSendNotification);
    timeline_.refresh(viewport_.getMaximumVisibleWidth(), viewport_.getMaximumVisibleHeight());
    refreshClipInspector();
    repaint();
}

void Workspace::timerCallback()
{
    const auto time = controller_.positionSeconds();
    const auto positionText = time < 0.0 && controller_.recording()
        ? juce::String::fromUTF8("카운트인")
        : juce::String::formatted("%02d:%06.3f", static_cast<int>(time) / 60, std::fmod(time, 60.0));
    position_.setText(positionText, juce::dontSendNotification);
    play_.setButtonText(controller_.playing() ? juce::String::fromUTF8("정지") : juce::String::fromUTF8("재생"));
    stop_.setButtonText(controller_.inputActive() ? juce::String::fromUTF8("입력 정지") : juce::String::fromUTF8("처음으로"));
    timeline_.repaint();
    recovery_.setTooltip(controller_.recoveryStatus());
    audition_.setButtonText(controller_.previewing() ? juce::String::fromUTF8("듣기 정지") : juce::String::fromUTF8("미리 듣기"));
}

void Workspace::paint(juce::Graphics& g)
{
    const auto left = sourceControl_.getWidth() + libraryPane_.getWidth();
    const auto bounds = getLocalBounds().withTrimmedLeft(left);

    g.fillAll(juce::Colour(0xff161a20));
    g.setColour(juce::Colour(0xff232832));
    g.fillRect(bounds.withHeight(88));
    if (libraryVisible_) g.fillRect(libraryPane_.getBounds());

    g.setColour(juce::Colour(0xffdce3ed));
    g.setFont(juce::FontOptions(16.0f, juce::Font::bold));
    const auto project = controller_.snapshot().project;
    const auto name = juce::String(project->name)
        + (controller_.dirty() ? juce::String::fromUTF8("  ·  미저장") : "");
    g.drawFittedText(name, bounds.getX() + 14, 7, std::max(1, bounds.getWidth() - 430), 28,
        juce::Justification::centredLeft, 1);

    g.setColour(juce::Colour(0xffa9b7ca));
    g.setFont(juce::FontOptions(12.0f));
    g.drawText("BPM", tempo_.getX() + 1, 32, tempo_.getWidth(), 13, juce::Justification::centredLeft);
}

void Workspace::resized()
{
    auto bounds = getLocalBounds();
    sourceControl_.setBounds(bounds.removeFromLeft(sourceControl_.desiredWidth()));
    library_.setBounds(3, 58, 38, 34);
    const auto libraryArea = bounds.removeFromLeft(libraryVisible_ ? 190 : 0);
    libraryPane_.setBounds(libraryArea);
    libraryTitle_.setBounds(12, 10, 166, 30);
    import_.setBounds(12, 44, 166, 32);
    chooseSoundFolder_.setBounds(12, 82, 166, 30);
    soundFolder_.setBounds(10, 118, 170, 22);
    soundSearch_.setBounds(12, 146, 166, 29);
    favouritesOnly_.setBounds(12, 181, 166, 28);
    audition_.setBounds(12, 215, 81, 28);
    favourite_.setBounds(97, 215, 81, 28);
    soundList_.setBounds(8, 251, 174, std::max(0, libraryArea.getHeight() - 261));

    auto header = bounds.removeFromTop(88).reduced(12, 4);
    auto title = header.removeFromTop(32);
    position_.setBounds(title.removeFromRight(124));
    auto projectActions = title.removeFromRight(270);
    header.removeFromTop(9);

    const auto row = [](juce::Rectangle<int> area, std::initializer_list<std::pair<juce::Component*, int>> controls) {
        int total = 0;
        for (const auto& [control, width] : controls) {
            if (control->isVisible()) total += width;
        }

        if (total == 0) return;

        const auto fullWidth = area.getWidth();
        int used = 0;
        const auto start = area.getX();
        for (const auto& [control, width] : controls) {
            if (!control->isVisible()) continue;
            const auto x = start + used * fullWidth / total;
            used += width;
            const auto right = start + used * fullWidth / total;
            control->setBounds(x + 2, area.getY(), std::max(0, right - x - 4), area.getHeight());
        }
    };

    row(projectActions, { { &open_, 62 }, { &save_, 60 }, { &undo_, 74 }, { &redo_, 74 } });
    row(header, { { &play_, 78 }, { &stop_, 88 }, { &tempo_, 64 }, { &meter_, 60 }, { &grid_, 116 },
        { &loop_, 94 }, { &punch_, 94 }, { &metronome_, 136 }, { &countIn_, 124 }, { &zoom_, 100 } });

    status_.setBounds(bounds.removeFromBottom(28).reduced(10, 0));

    if (tool_) {
        const auto height = std::min(tool_->getHeight() + 16, bounds.getHeight() * 47 / 100);
        toolViewport_.setBounds(bounds.removeFromBottom(height));
    }

    auto tools = bounds.removeFromBottom(36).reduced(8, 3);
    row(tools, { { &mixer_, 62 }, { &plugins_, 62 }, { &routing_, 68 }, { &automation_, 80 },
        { &piano_, 88 }, { &midi_, 86 }, { &input_, 90 }, { &closeTool_, 94 } });

    auto projectTools = bounds.removeFromBottom(31).reduced(8, 2);
    row(projectTools, { { &demo_, 78 }, { &markers_, 80 }, { &takes_, 80 }, { &render_, 146 }, { &recovery_, 130 } });

    row(bounds.removeFromBottom(31).reduced(8, 2), { { &clipInfo_, 228 }, { &clipGainLabel_, 62 },
        { &clipGain_, 60 }, { &setClipGain_, 86 }, { &crossfade_, 116 } });
    row(bounds.removeFromBottom(34).reduced(8, 2), { { &clipSelector_, 227 }, { &split_, 156 },
        { &fadeInLabel_, 62 }, { &fadeIn_, 58 }, { &fadeOutLabel_, 69 }, { &fadeOut_, 58 },
        { &fades_, 104 }, { &erase_, 88 } });

    viewport_.setBounds(bounds);
    timeline_.refresh(viewport_.getMaximumVisibleWidth(), viewport_.getMaximumVisibleHeight());
}

void Workspace::refreshTempo()
{
    tempoSource_ = controller_.snapshot();
    tempo_.setText(juce::String(tempoSource_.project->tempoMap.front().bpm, 2), false);
}

void Workspace::applyTempo()
{
    const auto input = tempo_.getText().trim();
    if (input.removeCharacters(".").isEmpty() || !input.containsOnly("0123456789.")
        || input.indexOfChar('.') != input.lastIndexOfChar('.')) {
        status_.setText(juce::String::fromUTF8("BPM은 20~300 사이의 숫자를 입력해주세요."), juce::dontSendNotification);
        return;
    }

    if (controller_.editTempo(input.getDoubleValue(), tempoSource_)) timeline_.grabKeyboardFocus();
    refreshTempo();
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
        soundList_.repaint();
        return;
    }

    soundResults_ = std::move(matches);
    soundList_.deselectAllRows();
    soundList_.updateContent();
    soundList_.repaint();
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

void Workspace::showProjectMenu()
{
    juce::PopupMenu menu;
    menu.addItem(1, juce::String::fromUTF8("새 프로젝트"));
    menu.addItem(2, juce::String::fromUTF8("프로젝트 열기…"));
    if (!recentProjects_.isEmpty()) menu.addSectionHeader(juce::String::fromUTF8("최근 프로젝트"));

    for (int index = 0; index < recentProjects_.size(); ++index) {
        const auto path = recentProjects_[index];
        if (!juce::File::isAbsolutePath(path)) continue;

        const auto folder = juce::File(path);
        menu.addItem(3 + index, folder.getFileName(), folder.getChildFile("project.json").existsAsFile());
    }

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(open_),
        [safe = juce::Component::SafePointer(this), recent = recentProjects_](int selected) {
            if (!safe) return;

            if (selected == 1) safe->controller_.createProject();
            if (selected == 2) safe->chooseOpenProject();
            if (selected >= 3 && selected - 3 < recent.size()) safe->openProject(juce::File(recent[selected - 3]));
        });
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
