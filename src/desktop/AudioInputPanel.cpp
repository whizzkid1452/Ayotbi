#include "AudioInputPanel.h"
#include "InputPanel.h"

#include <limits>
#include "WorkspaceColours.h"

namespace ayotbi::desktop {
namespace {

class AudioInputPanel final : public InputPanel, private juce::Timer {
public:
    AudioInputPanel(DesktopController& controller, TrackSelection selection, std::function<std::vector<project::Id>()> armed)
        : controller_(controller), selection_(std::move(selection)), armed_(std::move(armed)), choices_(controller.audioDeviceChoices())
    {
        setSize(620, 600);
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
        addAndMakeVisible(monitor_); monitor_.setButtonText(juce::String::fromUTF8("녹음 중 입력 듣기"));
        record_.setColour(juce::TextButton::buttonColourId, workspaceColours::recordColour);
        record_.onClick = [this] { beginInput(true); };
        listen_.onClick = [this] { beginInput(false); };
        stop_.onClick = [this] { controller_.stopInput(); };
        newTrack_.onClick = [this] {
            const auto before = controller_.snapshot();
            controller_.addAudioTrack();
            if (controller_.snapshot().revision != before.revision) updateTracks(true);
        };
        recover_.onClick = [this] {
            chooser_ = std::make_unique<juce::FileChooser>(juce::String::fromUTF8("중단된 녹음 WAV 복구 · 새 트랙의 0초에 추가"), controller_.folder().getChildFile(".local/recordings"), "*.wav");
            chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                [safe = juce::Component::SafePointer(this)](const juce::FileChooser& chooser) {
                    if (safe && chooser.getResult().existsAsFile()) safe->controller_.recoverRecording(chooser.getResult());
                });
        };
        addAndMakeVisible(status_); status_.setColour(juce::Label::textColourId, workspaceColours::secondary);
        addAndMakeVisible(latency_); latency_.setColour(juce::Label::textColourId, workspaceColours::secondary);
        addChildComponent(mapping_);
        mapping_.setColour(juce::Label::textColourId, workspaceColours::accent);
        status_.setFont(juce::Font(juce::FontOptions(13.0f)));
        target_.onChange = [this] {
            const auto index = target_.getSelectedItemIndex();
            if (selection_.select && index >= 0 && index < static_cast<int>(targets_.size()))
                selection_.select(targets_[static_cast<std::size_t>(index)]);
        };
        updateTracks(false); startTimerHz(5);
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(workspaceColours::surface); g.setColour(workspaceColours::text);
        g.setFont(juce::FontOptions(22.0f)); g.drawText(juce::String::fromUTF8("오디오 입력과 녹음"), 24, 14, 570, 36, juce::Justification::centredLeft);
        g.setFont(juce::FontOptions(12.0f));
        const juce::String labels[] { juce::String::fromUTF8("드라이버"), juce::String::fromUTF8("입력 장치"), juce::String::fromUTF8("출력 장치"),
            juce::String::fromUTF8(mapping_.isVisible() ? "입력 듣기 트랙" : "녹음 트랙"),
            juce::String::fromUTF8(mapping_.isVisible() ? "단일 트랙 채널" : "입력 채널"), juce::String::fromUTF8("샘플레이트 / 버퍼"), juce::String::fromUTF8("추가 보정 (ms)") };
        for (int index = 0; index < 7; ++index) g.drawText(labels[index], 24, 68 + index * 42, 145, 30, juce::Justification::centredLeft);
        g.setColour(workspaceColours::secondary);
        g.drawFittedText(juce::String::fromUTF8("앱 듣기는 플러그인 보상 경로를 사용합니다. 직접 듣기는 앱 모니터링을 끄세요.\n추가 보정은 루프백 실측값만 입력 · 최대 1시간 · 정지 후 원본 보존"), 24, 410, 570, 42, juce::Justification::centredLeft, 2);
    }

    void resized() override
    {
        type_.setBounds(180, 68, 414, 30); input_.setBounds(180, 110, 414, 30); output_.setBounds(180, 152, 414, 30);
        target_.setBounds(180, 194, 294, 30); newTrack_.setBounds(484, 194, 110, 30);
        channels_.setBounds(180, 236, 414, 30); sampleRate_.setBounds(180, 278, 240, 30); blockSize_.setBounds(432, 278, 162, 30);
        adjustment_.setBounds(180, 320, 130, 30); monitor_.setBounds(330, 320, 264, 30);
        mapping_.setBounds(232, 14, 362, 36);
        latency_.setBounds(20, 366, 574, 34);
        record_.setBounds(24, 470, 174, 36); listen_.setBounds(220, 470, 174, 36); stop_.setBounds(416, 470, 178, 36);
        recover_.setBounds(24, 526, 174, 32); status_.setBounds(214, 518, 384, 68);
    }

    bool canStartInput() const override
    {
        return !controller_.busy() && !controller_.inputActive() && type_.getSelectedId() > 0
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

        controller_.startInput(configuration, std::move(selected), record, monitor);
    }
    void timerCallback() override
    {
        updateTracks(false);
        const bool available = !controller_.busy() && !controller_.inputActive();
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
        record_.setButtonText(linkedInputs ? juce::String(armed.size()) + juce::String::fromUTF8("트랙 녹음 시작") : juce::String::fromUTF8("녹음 시작"));
        record_.setEnabled(canStartInput());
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
    project::Id lastTrackSelection_;

    std::vector<AudioDeviceChoices> choices_;
    std::vector<project::Id> targets_;
    project::Id generation_;
    project::Revision revision_ = std::numeric_limits<project::Revision>::max();
    juce::ComboBox type_, input_, output_, target_, channels_, sampleRate_, blockSize_;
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
    std::function<std::vector<project::Id>()> armed)
{
    return std::make_unique<AudioInputPanel>(controller, std::move(selection), std::move(armed));
}

}
