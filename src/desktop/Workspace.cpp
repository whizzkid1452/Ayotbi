#include "Workspace.h"
#include "AudioInputPanel.h"
#include "MidiInputPanel.h"
#include "PianoRollPanel.h"
#include "MixerPanel.h"
#include "RecoveryPanel.h"
#include "RenderPanel.h"
#include "VersionPanel.h"

#include <cmath>

namespace ayotbi::desktop {

Workspace::Workspace(juce::File folder, bool demo) : controller_(std::move(folder)), timeline_(controller_)
{
    setSize(1100, 720);
    setWantsKeyboardFocus(true);
    import_.setButtonText(juce::String::fromUTF8("오디오 가져오기"));
    addAndMakeVisible(input_); input_.onClick = [this] { inputWindow_ = createAudioInputWindow(controller_); };
    addAndMakeVisible(mixer_); mixer_.onClick = [this] { mixerWindow_ = createMixerWindow(controller_); };
    addAndMakeVisible(midi_); midi_.onClick = [this] { midiWindow_ = createMidiInputWindow(controller_); };
    addAndMakeVisible(render_); render_.onClick = [this] { renderWindow_ = createRenderWindow(controller_); };
    addAndMakeVisible(version_); version_.onClick = [this] { versionWindow_ = createVersionWindow(controller_); };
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
    for (auto* button : { &split_, &fades_, &erase_ }) {
        addAndMakeVisible(button);
        button->setColour(juce::TextButton::buttonColourId, juce::Colour(0xff29343f));
    }
    split_.onClick = [this] { timeline_.splitSelected(); };
    erase_.onClick = [this] { timeline_.deleteSelected(); };
    fades_.onClick = [this] { applyFades(); };
    for (auto* field : { &fadeIn_, &fadeOut_ }) {
        addAndMakeVisible(field); field->setInputRestrictions(10, "0123456789.");
        field->setColour(juce::TextEditor::backgroundColourId, juce::Colour(0xff222b35));
        field->onReturnKey = [this] { applyFades(); };
    }
    fadeIn_.setTitle(juce::String::fromUTF8("페이드 인 밀리초")); fadeOut_.setTitle(juce::String::fromUTF8("페이드 아웃 밀리초"));
    for (auto* label : { &clipInfo_, &fadeInLabel_, &fadeOutLabel_ }) {
        addAndMakeVisible(label); label->setColour(juce::Label::textColourId, juce::Colour(0xff9baabd));
        label->setFont(juce::Font(juce::FontOptions(12.0f)));
    }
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

Workspace::~Workspace() { stopTimer(); controller_.onChange = {}; viewport_.setViewedComponent(nullptr, false); }

void Workspace::refresh()
{
    const bool inputActive = controller_.inputActive();
    const bool editingLocked = inputActive || controller_.automationRecording() || controller_.editingLocked();
    const bool available = !controller_.busy() && !inputActive;
    import_.setEnabled(available && !editingLocked); open_.setEnabled(available); save_.setEnabled(available && !editingLocked);
    input_.setEnabled(!editingLocked); midi_.setEnabled(!editingLocked); mixer_.setEnabled(!editingLocked);
    version_.setEnabled(!editingLocked);
    undo_.setEnabled(controller_.canUndo() && !editingLocked); redo_.setEnabled(controller_.canRedo() && !editingLocked);
    timeline_.setEnabled(!editingLocked);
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
    position_.setText(juce::String::formatted("%02d:%06.3f", static_cast<int>(time) / 60, std::fmod(time, 60.0)), juce::dontSendNotification);
    play_.setButtonText(controller_.playing() ? juce::String::fromUTF8("정지") : juce::String::fromUTF8("재생"));
    stop_.setButtonText(controller_.inputActive() ? juce::String::fromUTF8("입력 정지") : juce::String::fromUTF8("처음으로"));
    timeline_.repaint();
    recoveryStatus_.setText(controller_.recoveryStatus(), juce::dontSendNotification);
}

void Workspace::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colour(0xff141920));
    g.setColour(juce::Colour(0xff1c232c)); g.fillRect(0, 0, getWidth(), 128);
    g.setColour(juce::Colour(0xff5dd6c5)); g.setFont(juce::FontOptions(24.0f, juce::Font::bold));
    g.drawText("ayotbi", 24, 16, 116, 36, juce::Justification::centredLeft);
    g.setColour(juce::Colour(0xffe9eff4)); g.setFont(juce::FontOptions(16.0f));
    g.drawText(juce::String(controller_.snapshot().project->name) + (controller_.dirty() ? juce::String::fromUTF8("  •") : ""), 158, 17, 370, 34, juce::Justification::centredLeft);
    g.setColour(juce::Colour(0xff8797a9)); g.setFont(juce::FontOptions(11.0f));
    g.drawText(juce::String(controller_.snapshot().project->tempoMap.front().bpm, 1) + " BPM   /   4:4   /   "
        + juce::String(controller_.snapshot().project->sampleRateHz / 1000.0, 1) + " kHz", 548, 20, 230, 28, juce::Justification::centredLeft);
    g.drawText(juce::String::fromUTF8("축소"), getWidth() - 212, 78, 35, 28, juce::Justification::centredLeft);
    g.drawText(juce::String::fromUTF8("확대"), getWidth() - 49, 78, 35, 28, juce::Justification::centredLeft);
    g.drawText(juce::String::fromUTF8("프로젝트 폴더: ") + controller_.folder().getFullPathName(), 24, getHeight() - 58, getWidth() - 48, 20, juce::Justification::centredLeft);
}

void Workspace::resized()
{
    open_.setBounds(24, 76, 64, 32); save_.setBounds(94, 76, 64, 32); import_.setBounds(172, 76, 132, 32);
    undo_.setBounds(328, 76, 88, 32); redo_.setBounds(422, 76, 88, 32);
    play_.setBounds(536, 76, 72, 32); stop_.setBounds(614, 76, 88, 32); demo_.setBounds(716, 76, 82, 32);
    position_.setBounds(getWidth() - 180, 19, 155, 30); zoom_.setBounds(getWidth() - 177, 77, 120, 30);
    input_.setBounds(getWidth() - 300, 20, 106, 30);
    midi_.setBounds(804, 76, 82, 32); mixer_.setBounds(716, 76, 82, 32);
    render_.setBounds(24, getHeight() - 90, 190, 28);
    version_.setBounds(220, getHeight() - 90, 102, 28);
    recovery_.setBounds(328, getHeight() - 90, 154, 28); recoveryStatus_.setBounds(500, getHeight() - 90, getWidth() - 524, 28);
    viewport_.setBounds(0, 128, getWidth(), getHeight() - 268);
    const int inspectorY = getHeight() - 130;
    clipSelector_.setBounds(20, inspectorY - 8, 288, 27); clipInfo_.setBounds(18, inspectorY + 20, 300, 24);
    split_.setBounds(328, inspectorY, 158, 32);
    fadeInLabel_.setBounds(500, inspectorY, 56, 32); fadeIn_.setBounds(556, inspectorY, 70, 32);
    fadeOutLabel_.setBounds(638, inspectorY, 70, 32); fadeOut_.setBounds(708, inspectorY, 70, 32);
    fades_.setBounds(794, inspectorY, 108, 32); erase_.setBounds(918, inspectorY, 104, 32);
    status_.setBounds(20, getHeight() - 34, getWidth() - 40, 24);
    timeline_.refresh(viewport_.getMaximumVisibleWidth(), viewport_.getMaximumVisibleHeight());
}

void Workspace::refreshClipInspector()
{
    const auto snapshot = controller_.snapshot();
    clipSelector_.clear(juce::dontSendNotification); clipOptions_.clear();
    for (const auto& [id, clip] : snapshot.project->audioClips) {
        clipOptions_.push_back(id);
        clipSelector_.addItem(juce::String(snapshot.project->tracks.at(clip.trackId).name) + " @ "
            + juce::String(project::secondsAtTicks(*snapshot.project, clip.position), 3) + " s", static_cast<int>(clipOptions_.size()));
        if (id == timeline_.selectedClip()) clipSelector_.setSelectedId(static_cast<int>(clipOptions_.size()), juce::dontSendNotification);
    }
    const auto selected = snapshot.project->audioClips.find(timeline_.selectedClip());
    const bool enabled = selected != snapshot.project->audioClips.end();
    const bool available = enabled && !controller_.inputActive() && !controller_.automationRecording() && !controller_.editingLocked();
    for (auto* button : { &split_, &fades_, &erase_ }) button->setEnabled(available);
    fadeIn_.setEnabled(available); fadeOut_.setEnabled(available);
    if (!enabled) {
        clipInfo_.setText(juce::String::fromUTF8("본문: 이동 · 양끝: 트림 · S: 분할"), juce::dontSendNotification);
        shownClip_.reset(); shownId_.clear(); return;
    }
    const auto& clip = selected->second;
    const auto& asset = snapshot.project->assets.at(clip.assetHash);
    clipInfo_.setText(juce::String::fromUTF8("시작 ") + juce::String(project::secondsAtTicks(*snapshot.project, clip.position), 3)
        + juce::String::fromUTF8("초 · 길이 ") + juce::String(static_cast<double>(clip.sourceLength.value) / asset.sampleRateHz, 3)
        + juce::String::fromUTF8("초"), juce::dontSendNotification);
    if (!shownClip_ || *shownClip_ != clip || shownId_ != selected->first) {
        fadeIn_.setText(juce::String(static_cast<double>(clip.fadeIn.value) / asset.sampleRateHz * 1000, 2), false);
        fadeOut_.setText(juce::String(static_cast<double>(clip.fadeOut.value) / asset.sampleRateHz * 1000, 2), false);
        shownClip_ = clip; shownId_ = selected->first;
    }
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
