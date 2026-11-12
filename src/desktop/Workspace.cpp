#include "Workspace.h"
#include "AudioInputPanel.h"
#include "MidiInputPanel.h"
#include "PianoRollPanel.h"
#include "MixerPanel.h"
#include "MarkerPanel.h"
#include "TakePanel.h"
#include "RecoveryPanel.h"
#include "RenderPanel.h"

#include <cmath>

namespace ayotbi::desktop {

Workspace::Workspace(juce::File folder, bool demo) : controller_(std::move(folder)), timeline_(controller_), sourceControl_(controller_)
{
    setSize(defaultWidth, defaultHeight);
    setWantsKeyboardFocus(true);
    import_.setButtonText(juce::String::fromUTF8("오디오 가져오기"));
    addAndMakeVisible(input_); input_.onClick = [this] { inputWindow_ = createAudioInputWindow(controller_); };
    addAndMakeVisible(mixer_); mixer_.onClick = [this] { mixerWindow_ = createMixerWindow(controller_); };
    addAndMakeVisible(midi_); midi_.onClick = [this] { midiWindow_ = createMidiInputWindow(controller_); };
    addAndMakeVisible(markers_); markers_.onClick = [this] { markerWindow_ = createMarkerWindow(controller_); };
    addAndMakeVisible(takes_); takes_.onClick = [this] { takeWindow_ = createTakeWindow(controller_, timeline_); };
    addAndMakeVisible(render_); render_.onClick = [this] { renderWindow_ = createRenderWindow(controller_); };
    addAndMakeVisible(sourceControl_);
    sourceControl_.onToggle = [this] { resized(); repaint(); };
    addAndMakeVisible(recovery_); recovery_.onClick = [this] { recoveryWindow_ = createRecoveryWindow(controller_); };
    for (auto* button : { &import_, &open_, &save_, &play_, &stop_, &undo_, &redo_, &demo_ }) {
        addAndMakeVisible(button);
        button->setColour(juce::TextButton::buttonColourId, juce::Colour(0xff29343f));
        button->setColour(juce::TextButton::textColourOffId, juce::Colour(0xffdce4ec));
    }
    import_.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff257b72));
    play_.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff257b72));
    import_.onClick = [this] { chooseAudio(); };
    open_.onClick = [this] { chooseProject(); };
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
    timeline_.onMidiEdit = [this](project::Id id) { pianoWindow_ = createPianoRollWindow(controller_, std::move(id)); };
    timeline_.onSelection = [this] { refreshClipInspector(); };
    addAndMakeVisible(tempo_);
    tempo_.setTitle("BPM");
    tempo_.setInputRestrictions(12, "0123456789.");
    tempo_.setSelectAllWhenFocused(true);
    tempo_.onReturnKey = [this] { applyTempo(); };
    tempo_.onEscapeKey = [this] { refreshTempo(); timeline_.grabKeyboardFocus(); };
    tempo_.onFocusLost = [this] { refreshTempo(); };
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
    addAndMakeVisible(recoveryStatus_); recoveryStatus_.setColour(juce::Label::textColourId, juce::Colour(0xff9baabd));
    addAndMakeVisible(position_); position_.setFont(juce::Font(juce::FontOptions(20.0f)));
    position_.setColour(juce::Label::textColourId, juce::Colour(0xffe9eff4));
    controller_.onChange = [this] { refresh(); };
    refresh(); startTimerHz(30);
    if (controller_.folder().getChildFile("project.json").existsAsFile()) controller_.open(controller_.folder());
    else if (demo) controller_.createDemo();
}

Workspace::~Workspace()
{
    stopTimer();
    tempo_.onFocusLost = {};
    controller_.onChange = {};
    viewport_.setViewedComponent(nullptr, false);
}

void Workspace::refresh()
{
    const bool inputActive = controller_.inputActive();
    const bool editingLocked = inputActive || controller_.automationRecording() || controller_.editingLocked();
    const bool available = !controller_.busy() && !inputActive;
    import_.setEnabled(available && !editingLocked); open_.setEnabled(available); save_.setEnabled(available && !editingLocked);
    input_.setEnabled(!editingLocked); midi_.setEnabled(!editingLocked); mixer_.setEnabled(!editingLocked);
    undo_.setEnabled(controller_.canUndo() && !editingLocked); redo_.setEnabled(controller_.canRedo() && !editingLocked);
    timeline_.setEnabled(!editingLocked);
    tempo_.setEnabled(available && !editingLocked);
    grid_.setEnabled(!editingLocked);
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
    mixer_.setVisible(!controller_.snapshot().project->tracks.empty());
    demo_.setVisible(controller_.snapshot().project->tracks.empty()); demo_.setEnabled(!controller_.busy());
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
    recoveryStatus_.setText(controller_.recoveryStatus(), juce::dontSendNotification);
}

void Workspace::paint(juce::Graphics& g)
{
    const auto left = sourceControl_.desiredWidth();
    const auto width = std::max(1, getWidth() - left);
    const auto scale = std::min(1.0, width / 1100.0);
    const auto x = [&](int value) { return left + static_cast<int>(std::lround(value * scale)); };
    const auto w = [&](int value) { return static_cast<int>(std::lround(value * scale)); };

    g.fillAll(juce::Colour(0xff141920));
    g.setColour(juce::Colour(0xff1c232c));
    g.fillRect(left, 0, width, 128);
    g.setColour(juce::Colour(0xff5dd6c5));
    g.setFont(juce::FontOptions(24.0f, juce::Font::bold));
    g.drawText("ayotbi", x(24), 16, w(116), 36, juce::Justification::centredLeft);
    g.setColour(juce::Colour(0xffe9eff4));
    g.setFont(juce::FontOptions(16.0f));
    g.drawText(juce::String(controller_.snapshot().project->name) + (controller_.dirty() ? juce::String::fromUTF8("  •") : ""),
        x(158), 17, w(370), 34, juce::Justification::centredLeft, true);

    g.setColour(juce::Colour(0xff8797a9));
    g.setFont(juce::FontOptions(11.0f));
    g.drawText("BPM", x(596), 20, w(36), 28, juce::Justification::centredLeft);
    g.drawText("4/4  /  " + juce::String(controller_.snapshot().project->sampleRateHz / 1000.0, 1) + " kHz",
        x(527), 50, w(108), 20, juce::Justification::centredLeft);
    g.drawText(juce::String::fromUTF8("축소"), getWidth() - w(212), 78, w(35), 28, juce::Justification::centredLeft);
    g.drawText(juce::String::fromUTF8("확대"), getWidth() - w(49), 78, w(35), 28, juce::Justification::centredLeft);
    g.drawText(juce::String::fromUTF8("프로젝트 폴더: ") + controller_.folder().getFullPathName(), x(24),
        getHeight() - 58, width - w(48), 20, juce::Justification::centredLeft, true);
}

void Workspace::resized()
{
    const auto left = sourceControl_.desiredWidth();
    const auto width = std::max(1, getWidth() - left);
    const auto scale = std::min(1.0, width / 1100.0);
    const auto w = [&](int value) { return static_cast<int>(std::lround(value * scale)); };
    const auto place = [&](juce::Component& component, int x, int y, int size, int height) {
        component.setBounds(left + w(x), y, w(size), height);
    };

    sourceControl_.setBounds(0, 0, left, getHeight());
    place(tempo_, 526, 20, 66, 28);
    place(grid_, 640, 20, 140, 28);
    place(loop_, 640, 51, 140, 22);
    place(markers_, 792, 51, 84, 22);
    place(takes_, 886, 51, 84, 22);
    place(punch_, 980, 51, 96, 22);
    place(metronome_, 158, 51, 160, 22);
    place(countIn_, 328, 51, 182, 22);
    place(open_, 24, 76, 64, 32);
    place(save_, 94, 76, 64, 32);
    place(import_, 172, 76, 132, 32);
    place(undo_, 328, 76, 88, 32);
    place(redo_, 422, 76, 88, 32);
    place(play_, 536, 76, 72, 32);
    place(stop_, 614, 76, 88, 32);
    place(demo_, 716, 76, 82, 32);
    place(mixer_, 716, 76, 82, 32);
    place(midi_, 804, 76, 82, 32);
    position_.setBounds(getWidth() - w(180), 19, w(155), 30);
    zoom_.setBounds(getWidth() - w(177), 77, w(120), 30);
    input_.setBounds(getWidth() - w(300), 20, w(106), 30);

    place(render_, 24, getHeight() - 90, 190, 28);
    place(recovery_, 220, getHeight() - 90, 154, 28);
    place(recoveryStatus_, 390, getHeight() - 90, 350, 28);
    place(clipGainLabel_, 755, getHeight() - 90, 55, 28);
    place(clipGain_, 810, getHeight() - 90, 56, 28);
    place(setClipGain_, 875, getHeight() - 90, 86, 28);
    place(crossfade_, 971, getHeight() - 90, 112, 28);
    viewport_.setBounds(left, 128, width, getHeight() - 268);

    const int inspectorY = getHeight() - 130;
    place(clipSelector_, 20, inspectorY - 8, 288, 27);
    place(clipInfo_, 18, inspectorY + 20, 300, 24);
    place(split_, 328, inspectorY, 158, 32);
    place(fadeInLabel_, 500, inspectorY, 56, 32);
    place(fadeIn_, 556, inspectorY, 70, 32);
    place(fadeOutLabel_, 638, inspectorY, 70, 32);
    place(fadeOut_, 708, inspectorY, 70, 32);
    place(fades_, 794, inspectorY, 108, 32);
    place(erase_, 918, inspectorY, 104, 32);
    status_.setBounds(left + w(20), getHeight() - 34, width - w(40), 24);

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

void Workspace::chooseAudio()
{
    chooser_ = std::make_unique<juce::FileChooser>(juce::String::fromUTF8("오디오 파일 가져오기"), juce::File {}, "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safe = juce::Component::SafePointer(this)](const juce::FileChooser& chooser) {
            if (safe && chooser.getResult().existsAsFile()) safe->controller_.importFile(chooser.getResult());
        });
}

void Workspace::chooseProject()
{
    chooser_ = std::make_unique<juce::FileChooser>(juce::String::fromUTF8("project.json 열기"), controller_.folder(), "project.json");
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safe = juce::Component::SafePointer(this)](const juce::FileChooser& chooser) {
            if (safe && chooser.getResult().existsAsFile()) safe->controller_.open(chooser.getResult().getParentDirectory());
        });
}

bool Workspace::keyPressed(const juce::KeyPress& key)
{
    if (key.getModifiers().isCtrlDown() && key.getModifiers().isShiftDown() &&
        juce::CharacterFunctions::toLowerCase(key.getTextCharacter()) == 'g') {
        sourceControl_.toggle();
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

void Workspace::filesDropped(const juce::StringArray& files, int, int)
{
    if (files.size() == 1) controller_.importFile(juce::File(files[0]));
    else juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon, juce::String::fromUTF8("오디오 가져오기"), juce::String::fromUTF8("파일을 하나씩 가져와주세요."));
}

}
