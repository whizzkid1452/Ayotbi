#include "AudioInputPanel.h"
#include "InputPanel.h"
#include "RecoveryPanel.h"
#include "WorkspaceColours.h"

#include <array>
#include <limits>

namespace ayotbi::desktop {
namespace {

juce::String tr(const char* value) { return juce::String::fromUTF8(value); }

class AudioInputPanel final : public InputPanel, private juce::Timer {
public:
    AudioInputPanel(DesktopController& controller, TrackSelection selection, std::function<std::vector<project::Id>()> armed,
        std::function<project::Id()> armedMidi)
        : controller_(controller), selection_(std::move(selection)), armed_(std::move(armed)), armedMidi_(std::move(armedMidi)),
          choices_(controller.audioDeviceChoices())
    {
        getProperties().set("detailFlexible", true);
        getProperties().set("detailMinimumHeight", 504);
        addAndMakeVisible(heading_);
        heading_.setFont(workspaceColours::titleFont());
        const char* names[] { "드라이버", "입력 장치", "출력 장치", "녹음 대상", "입력 채널", "카운트인", "샘플레이트", "버퍼", "추가 보정 (ms)" };
        for (std::size_t index = 0; index < captions_.size(); ++index) {
            auto& label = captions_[index];
            addAndMakeVisible(label);
            label.setText(tr(names[index]), juce::dontSendNotification);
            label.setFont(workspaceColours::captionFont());
            label.setColour(juce::Label::textColourId, workspaceColours::secondary);
        }
        addAndMakeVisible(countIn_);
        countIn_.setTitle(tr("녹음 카운트인"));
        countIn_.addItemList({ tr("끔"), tr("1마디"), tr("2마디") }, static_cast<int>(engine::RecordingCountIn::off));
        countIn_.onChange = [this] {
            controller_.setRecordingCountIn(static_cast<engine::RecordingCountIn>(countIn_.getSelectedId()));
        };
        addAndMakeVisible(punch_);
        addAndMakeVisible(loop_);
        punch_.onClick = [this] { controller_.togglePunchRecording(); timerCallback(); };
        loop_.onClick = [this] { controller_.togglePlaybackLoop(); timerCallback(); };
        addAndMakeVisible(range_);
        range_.setTitle(tr("루프와 펀치 범위"));
        addAndMakeVisible(hint_);
        hint_.setColour(juce::Label::textColourId, workspaceColours::secondary);
        addAndMakeVisible(midiInput_);
        midiInput_.setTitle(tr("동시 녹음 MIDI 입력 장치"));
        midiInput_.setTextWhenNothingSelected(tr("MIDI 입력 장치 선택"));
        addAndMakeVisible(midiTarget_);
        midiTarget_.setColour(juce::Label::textColourId, workspaceColours::secondary);
        setSize(820, 504);
        for (auto* combo : { &type_, &input_, &output_, &target_, &channels_, &sampleRate_, &blockSize_ }) addAndMakeVisible(combo);
        type_.setTitle(juce::String::fromUTF8("오디오 드라이버")); input_.setTitle(juce::String::fromUTF8("입력 장치"));
        output_.setTitle(juce::String::fromUTF8("출력 장치")); target_.setTitle(juce::String::fromUTF8("녹음 트랙"));
        for (std::size_t index = 0; index < choices_.size(); ++index) type_.addItem(choices_[index].type, static_cast<int>(index + 1));
        type_.onChange = [this] { updateDevices(); };
        type_.setSelectedId(choices_.empty() ? 0 : 1);
        input_.setTextWhenNothingSelected(juce::String::fromUTF8("입력 장치 선택"));
        output_.setTextWhenNothingSelected(juce::String::fromUTF8("출력 장치 선택"));
        channels_.addItem(juce::String::fromUTF8("모노 · 입력 1"), 1); channels_.addItem(juce::String::fromUTF8("스테레오 · 입력 1+2"), 2); channels_.setSelectedId(1);
        for (int rate : { 44100, 48000, 96000 }) sampleRate_.addItem(juce::String(rate) + " Hz", rate);
        sampleRate_.setSelectedId(48000);
        for (int size : { 64, 128, 256, 512, 1024 }) blockSize_.addItem(juce::String(size), size);
        blockSize_.setSelectedId(256);
        addAndMakeVisible(adjustment_); adjustment_.setText("0"); adjustment_.setInputRestrictions(10, "0123456789.-");
        adjustment_.setTitle(juce::String::fromUTF8("루프백 측정 후 추가 보정 밀리초"));
        for (auto* button : { &record_, &listen_, &stop_, &newTrack_, &recover_ }) addAndMakeVisible(button);
        addAndMakeVisible(monitor_);
        monitor_.setButtonText(tr("앱에서 입력 듣기"));
        channels_.setTitle(tr("입력 채널"));
        sampleRate_.setTitle(tr("녹음 샘플레이트"));
        blockSize_.setTitle(tr("녹음 버퍼 크기"));
        monitor_.setTooltip(tr("장치에서 직접 듣는 경우 앱 모니터링을 끄세요."));
        record_.setColour(juce::TextButton::buttonColourId, workspaceColours::recordColour);
        record_.onClick = [this] { beginInput(true); };
        listen_.onClick = [this] { beginInput(false); };
        stop_.onClick = [this] { controller_.stopInput(); };
        newTrack_.onClick = [this] {
            const auto before = controller_.snapshot();
            controller_.addAudioTrack();
            if (controller_.snapshot().revision != before.revision) updateTracks(true);
        };
        recover_.onClick = [this] { chooser_ = chooseInterruptedRecording(*this, controller_); };
        addAndMakeVisible(status_); status_.setColour(juce::Label::textColourId, workspaceColours::secondary);
        addAndMakeVisible(latency_); latency_.setColour(juce::Label::textColourId, workspaceColours::secondary);
        addChildComponent(mapping_);
        mapping_.setColour(juce::Label::textColourId, workspaceColours::accent);
        status_.setFont(juce::Font(workspaceColours::labelFont()));
        target_.onChange = [this] {
            const auto index = target_.getSelectedItemIndex();
            if (selection_.select && index >= 0 && index < static_cast<int>(targets_.size()))
                selection_.select(targets_[static_cast<std::size_t>(index)]);
        };
        updateTracks(false);
        timerCallback();
        startTimerHz(5);
    }

    void paint(juce::Graphics& g) override { g.fillAll(workspaceColours::surface); }

    void resized() override
    {
        auto area = getLocalBounds().reduced(16, 10);
        auto title = area.removeFromTop(30);
        stop_.setBounds(title.removeFromRight(136));
        heading_.setBounds(title);
        status_.setBounds(area.removeFromTop(32));
        auto actions = area.removeFromTop(30);
        record_.setBounds(actions.removeFromLeft(std::min(164, actions.getWidth() / 3)));
        actions.removeFromLeft(5);
        listen_.setBounds(actions.removeFromLeft(std::min(130, actions.getWidth() / 2)));
        monitor_.setBounds(actions);
        area.removeFromTop(8);

        const std::array<juce::Component*, 9> fields { &type_, &input_, &output_, &target_, &channels_, &countIn_, &sampleRate_, &blockSize_, &adjustment_ };
        for (std::size_t i = 0; i < fields.size(); i += 3) {
            auto row = area.removeFromTop(52);
            for (std::size_t j = 0; j < 3; ++j) {
                auto cell = row.removeFromLeft(row.getWidth() / static_cast<int>(3 - j)).withTrimmedRight(5);
                captions_[i + j].setBounds(cell.removeFromTop(18));
                fields[i + j]->setBounds(cell.removeFromTop(28));
            }
        }
        auto target = area.removeFromTop(28);
        newTrack_.setBounds(target.removeFromLeft(90));
        mapping_.setBounds(target);
        auto midiRow = area.removeFromTop(52);
        midiTarget_.setBounds(midiRow.removeFromTop(20));
        midiInput_.setBounds(midiRow.removeFromTop(28));
        area.removeFromTop(5);
        auto range = area.removeFromTop(28);
        punch_.setBounds(range.removeFromLeft(88));
        loop_.setBounds(range.removeFromLeft(78));
        range_.setBounds(range);
        hint_.setBounds(area.removeFromTop(42));
        latency_.setBounds(area.removeFromTop(32));
        recover_.setBounds(area.removeFromTop(28).removeFromLeft(144));
    }

    bool canStartInput() const override
    {
        return !controller_.busy() && !controller_.inputActive() && !controller_.editingLocked() && type_.getSelectedId() > 0
            && input_.getSelectedId() > 0 && output_.getSelectedId() > 0 && target_.getSelectedId() > 0;
    }

    bool selectInputTrack(const project::Id& id) override
    {
        updateTracks(false);
        const auto found = std::find(targets_.begin(), targets_.end(), id);
        if (found == targets_.end()) return false;

        target_.setSelectedId(static_cast<int>(found - targets_.begin()) + 1, juce::dontSendNotification);
        return true;
    }

    void beginInput(bool record) override
    {
        if (canStartInput()) start(record, !record || monitor_.getToggleState());
    }

private:
    void updateDevices()
    {
        input_.clear(); output_.clear();
        const auto index = type_.getSelectedItemIndex();
        if (index < 0 || index >= static_cast<int>(choices_.size())) return;
        input_.addItemList(choices_[static_cast<std::size_t>(index)].inputs, 1);
        output_.addItemList(choices_[static_cast<std::size_t>(index)].outputs, 1);
    }
    void updateTracks(bool chooseLast)
    {
        const auto current = controller_.snapshot();
        const auto shared = selection_.track();
        if (!chooseLast && current.generation == generation_ && current.revision == revision_ && shared == lastTrackSelection_) return;
        const auto index = target_.getSelectedItemIndex();
        auto previous = index >= 0 && index < static_cast<int>(targets_.size())
            ? targets_[static_cast<std::size_t>(index)] : project::Id {};
        if (shared != lastTrackSelection_ && !shared.empty()) previous = shared;

        lastTrackSelection_ = shared;
        target_.clear(juce::dontSendNotification);
        targets_.clear();
        for (const auto& id : current.project->trackOrder) {
            const auto& track = current.project->tracks.at(id);
            if (track.kind != project::TrackKind::audio) continue;
            targets_.push_back(id); target_.addItem(juce::String(track.name), static_cast<int>(targets_.size()));
            if (id == previous) target_.setSelectedId(static_cast<int>(targets_.size()), juce::dontSendNotification);
        }
        if (chooseLast || target_.getSelectedId() == 0) target_.setSelectedId(targets_.empty() ? 0 : (chooseLast ? static_cast<int>(targets_.size()) : 1), juce::dontSendNotification);
        if (chooseLast && !targets_.empty() && selection_.select) selection_.select(targets_.back());
        generation_ = current.generation; revision_ = current.revision;
    }
    void start(bool record, bool monitor)
    {
        const auto index = target_.getSelectedItemIndex();
        if (index < 0 || index >= static_cast<int>(targets_.size())) return;
        const auto adjustment = adjustment_.getText();
        if (adjustment.removeCharacters("-.").isEmpty() || adjustment.indexOfChar('.') != adjustment.lastIndexOfChar('.')
            || adjustment.indexOfChar('-') != adjustment.lastIndexOfChar('-') || adjustment.indexOfChar('-') > 0) {
            status_.setText(juce::String::fromUTF8("추가 보정은 -500~500ms 숫자로 입력하세요."), juce::dontSendNotification); return;
        }
        engine::AudioDeviceConfiguration configuration;
        configuration.type = type_.getText(); configuration.input = input_.getSelectedId() ? input_.getText() : juce::String {};
        configuration.output = output_.getSelectedId() ? output_.getText() : juce::String {};
        configuration.channels = channels_.getSelectedId(); configuration.sampleRate = sampleRate_.getSelectedId();
        configuration.blockSize = blockSize_.getSelectedId(); configuration.manualAdjustmentMs = adjustment.getDoubleValue();
        auto selected = record && armed_ ? armed_() : std::vector<project::Id> {};
        if (selected.size() > 1) configuration.channels = static_cast<int>(selected.size());
        else selected = { targets_[static_cast<std::size_t>(index)] };

        std::optional<RecordingMidiInput> midi;
        if (const auto target = record && armedMidi_ ? armedMidi_() : project::Id {}; !target.empty()) {
            const auto input = midiInput_.getSelectedItemIndex();
            if (input < 0 || static_cast<std::size_t>(input) >= midiChoices_.size()) {
                status_.setText(tr("동시 녹음에 사용할 MIDI 입력 장치를 선택하세요."), juce::dontSendNotification);
                return;
            }
            midi = RecordingMidiInput { midiChoices_[static_cast<std::size_t>(input)].id, target };
        }
        controller_.startInput(configuration, std::move(selected), record, monitor, std::move(midi));
    }
    void updateMidiDevices()
    {
        auto choices = controller_.midiDeviceChoices();
        if (choices == midiChoices_) return;

        const auto index = midiInput_.getSelectedItemIndex();
        const auto previous = index >= 0 && static_cast<std::size_t>(index) < midiChoices_.size()
            ? midiChoices_[static_cast<std::size_t>(index)].id : juce::String {};
        midiChoices_ = std::move(choices);
        midiInput_.clear(juce::dontSendNotification);
        for (std::size_t device = 0; device < midiChoices_.size(); ++device) {
            const auto item = static_cast<int>(device + 1);
            midiInput_.addItem(midiChoices_[device].name, item);
            if (midiChoices_[device].id == previous) midiInput_.setSelectedId(item, juce::dontSendNotification);
        }
    }
    void timerCallback() override
    {
        updateTracks(false);
        const bool active = controller_.inputActive();
        const bool available = !controller_.busy() && !active && !controller_.editingLocked();
        for (auto* control : std::initializer_list<juce::Component*> { &type_, &input_, &output_, &target_, &channels_,
                 &countIn_, &sampleRate_, &blockSize_, &adjustment_, &monitor_, &punch_, &loop_ })
            control->setEnabled(available);
        const auto midi = armedMidi_ ? armedMidi_() : project::Id {};
        if (available && !midi.empty()) updateMidiDevices();
        midiInput_.setEnabled(available && !midi.empty());
        const auto current = controller_.snapshot();
        midiTarget_.setText(midi.empty() ? tr("MIDI 트랙에서 R을 눌러 동시 녹음에 추가하세요.")
            : tr("동시 녹음 MIDI 대상 · ") + juce::String::fromUTF8(current.project->tracks.at(midi).name.c_str()),
            juce::dontSendNotification);

        const bool recording = controller_.recording();
        heading_.setText(tr(recording ? "녹음 중 · 입력 설정 잠김" : active ? "입력 모니터링 중" : "오디오 입력과 녹음"), juce::dontSendNotification);
        heading_.setColour(juce::Label::textColourId, recording ? workspaceColours::recordColour : workspaceColours::text);
        hint_.setText(tr(active ? "입력 설정과 편집은 정지 후 변경할 수 있습니다." :
            "편곡 눈금에서 Shift+드래그해 녹음 범위를 지정합니다. 장치에서 직접 들을 때는 앱 모니터링을 끄세요."), juce::dontSendNotification);
        countIn_.setSelectedId(static_cast<int>(controller_.recordingCountIn()), juce::dontSendNotification);
        const auto loop = controller_.playbackLoop();
        loop_.setToggleState(loop && loop->enabled, juce::dontSendNotification);
        punch_.setToggleState(controller_.punchRange().has_value(), juce::dontSendNotification);
        if (loop) {
            const auto source = controller_.snapshot();
            range_.setText(juce::String(project::secondsAtTicks(*source.project, loop->begin), 3) + tr("초 → ")
                + juce::String(project::secondsAtTicks(*source.project, loop->end), 3) + tr("초"), juce::dontSendNotification);
        } else {
            range_.setText(tr("녹음 범위 미지정"), juce::dontSendNotification);
        }
        const auto armed = armed_ ? armed_() : std::vector<project::Id> {};
        const bool linkedInputs = armed.size() > 1;
        juce::StringArray inputs;
        const auto source = controller_.snapshot();
        for (std::size_t index = 0; index < armed.size(); ++index)
            inputs.add(juce::String::fromUTF8("입력 ") + juce::String(index + 1) + juce::String::fromUTF8(" → ")
                + juce::String::fromUTF8(source.project->tracks.at(armed[index]).name.c_str()));

        const auto mapping = inputs.joinIntoString(juce::String::fromUTF8(" · "));
        mapping_.setText(mapping, juce::dontSendNotification);
        mapping_.setTooltip(mapping);
        if (mapping_.isVisible() != linkedInputs) {
            mapping_.setVisible(linkedInputs);
            repaint();
        }
        record_.setButtonText(!midi.empty() ? tr("오디오·MIDI 녹음") : linkedInputs ? juce::String(armed.size()) + tr("트랙 녹음 시작") : tr("녹음 시작"));
        record_.setEnabled(canStartInput() && (midi.empty() || midiInput_.getSelectedId() != 0));
        listen_.setEnabled(canStartInput());
        newTrack_.setEnabled(available); stop_.setEnabled(controller_.inputActive());
        recover_.setEnabled(available);
        const auto report = controller_.pluginLatencyStatus();
        if (const auto* error = std::get_if<storage::StoreError>(&report)) latency_.setText(juce::String::fromUTF8("플러그인 지연 보고 실패: ") + juce::String(error->message), juce::dontSendNotification);
        else latency_.setText(juce::String::fromUTF8("최대 플러그인 경로 추정: ") + juce::String(std::get<PluginLatencyStatus>(report).paths.masterSamples)
            + juce::String::fromUTF8(" 샘플 · 입력 중 지연 변경 시 중단"), juce::dontSendNotification);
        if (observedStatus_ != controller_.status()) {
            observedStatus_ = controller_.status(); status_.setText(observedStatus_, juce::dontSendNotification);
        }
    }
    DesktopController& controller_;
    TrackSelection selection_;
    std::function<std::vector<project::Id>()> armed_;
    std::function<project::Id()> armedMidi_;
    std::vector<MidiDeviceChoice> midiChoices_;
    project::Id lastTrackSelection_;

    std::vector<AudioDeviceChoices> choices_;
    std::vector<project::Id> targets_;
    project::Id generation_;
    project::Revision revision_ = std::numeric_limits<project::Revision>::max();
    juce::ComboBox type_, input_, output_, target_, channels_, sampleRate_, blockSize_;
    std::array<juce::Label, 9> captions_;
    juce::Label heading_, range_, hint_, midiTarget_;
    juce::ComboBox countIn_, midiInput_;
    juce::ToggleButton punch_ { tr("펀치") }, loop_ { tr("루프") };
    juce::TextEditor adjustment_;
    juce::ToggleButton monitor_;
    juce::TextButton record_ { juce::String::fromUTF8("녹음 시작") }, listen_ { juce::String::fromUTF8("입력 모니터링") },
        stop_ { juce::String::fromUTF8("입력·녹음 정지") }, newTrack_ { juce::String::fromUTF8("트랙 추가") }, recover_ { juce::String::fromUTF8("중단된 WAV 복구") };
    juce::Label status_, latency_, mapping_;
    juce::String observedStatus_;
    std::unique_ptr<juce::FileChooser> chooser_;
};

}

std::unique_ptr<juce::Component> createAudioInputPanel(DesktopController& controller, TrackSelection selection,
    std::function<std::vector<project::Id>()> armed, std::function<project::Id()> armedMidi)
{
    return std::make_unique<AudioInputPanel>(controller, std::move(selection), std::move(armed), std::move(armedMidi));
}

}
