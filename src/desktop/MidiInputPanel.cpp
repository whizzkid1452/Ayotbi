#include "MidiInputPanel.h"
#include "BrowserPanel.h"
#include "InputPanel.h"
#include "PianoRollPanel.h"
#include "WorkspaceColours.h"

#include <algorithm>
#include <array>

namespace ayotbi::desktop {
namespace {

constexpr std::pair<project::GridDivision, const char*> inputDivisions[] {
    { project::GridDivision::off, "끄기" },
    { project::GridDivision::eighth, "1/8" },
    { project::GridDivision::sixteenth, "1/16" },
    { project::GridDivision::thirtySecond, "1/32" },
    { project::GridDivision::eighthTriplet, "1/8T" },
    { project::GridDivision::sixteenthTriplet, "1/16T" }
};

constexpr std::array drumPads {
    "Kick", "Stick", "Snare", "Clap", "E-Snare", "Low Tom", "Closed Hat", "Floor Tom",
    "Pedal Hat", "Low Tom", "Open Hat", "Mid Tom", "Hi-Mid Tom", "Crash", "High Tom", "Ride"
};
static_assert(drumPads.size() == project::drumPadCount);

class DrumPad final : public juce::TextButton, public juce::DragAndDropTarget, public juce::FileDragAndDropTarget {
public:
    std::function<void(const juce::File&)> onAssign;
    std::function<bool()> canAssign;

    bool isInterestedInDragSource(const SourceDetails& source) override
    {
        const auto path = source.description.toString();
        return canAssign && canAssign() && path.startsWith(BrowserPanel::dragPrefix) && path.endsWithIgnoreCase(".wav");
    }

    void itemDragEnter(const SourceDetails&) override { highlight(true); }
    void itemDragExit(const SourceDetails&) override { highlight(false); }

    void itemDropped(const SourceDetails& source) override
    {
        highlight(false);
        if (isInterestedInDragSource(source) && onAssign)
            onAssign(juce::File(source.description.toString().fromFirstOccurrenceOf(BrowserPanel::dragPrefix, false, false)));
    }

    bool isInterestedInFileDrag(const juce::StringArray& paths) override
    {
        return canAssign && canAssign() && paths.size() == 1 && paths[0].endsWithIgnoreCase(".wav");
    }

    void fileDragEnter(const juce::StringArray&, int, int) override { highlight(true); }
    void fileDragExit(const juce::StringArray&) override { highlight(false); }

    void filesDropped(const juce::StringArray& paths, int, int) override
    {
        highlight(false);
        if (isInterestedInFileDrag(paths) && onAssign) onAssign(juce::File(paths[0]));
    }

private:
    void highlight(bool over)
    {
        if (over) setColour(buttonColourId, workspaceColours::accent);
        else removeColour(buttonColourId);
    }
};

class MidiInputPanel final : public InputPanel, private juce::Timer, private juce::MidiKeyboardState::Listener {
public:
    MidiInputPanel(DesktopController& controller, TrackSelection selection, const ShortcutSettings& shortcuts)
        : controller_(controller), selection_(std::move(selection)), keyboard_(keys_, juce::MidiKeyboardComponent::horizontalKeyboard)
    {
        setSize(720, 665);
        controller_.prepareKeyboard(); keys_.addListener(this);
        for (auto* combo : { &input_, &target_, &instrument_, &inputGrid_, &overdub_ }) addAndMakeVisible(combo);
        inputGrid_.setTitle(juce::String::fromUTF8("입력 퀀타이즈"));
        overdub_.setTitle(juce::String::fromUTF8("새 클립 녹음 또는 선택 클립 덧녹음"));
        for (const auto& [division, label] : inputDivisions)
            inputGrid_.addItem(juce::String::fromUTF8(label), static_cast<int>(division));
        inputGrid_.setSelectedId(static_cast<int>(project::GridDivision::off), juce::dontSendNotification);
        input_.setTitle(juce::String::fromUTF8("MIDI 입력 장치")); target_.setTitle(juce::String::fromUTF8("MIDI 녹음 트랙"));
        instrument_.setTitle(juce::String::fromUTF8("연결할 악기"));
        for (auto* button : { &newTrack_, &connect_, &scan_, &sine_, &record_, &listen_, &stop_, &recover_, &export_, &piano_ }) addAndMakeVisible(button);
        newTrack_.onClick = [this] {
            const auto before = controller_.snapshot();
            controller_.addMidiTrack();
            if (controller_.snapshot().revision != before.revision) updateTracks(true);
        };
        connect_.onClick = [this] {
            const auto index = instrument_.getSelectedItemIndex();
            if (index >= 0 && index < static_cast<int>(instruments_.size())) controller_.connectInstrument(targetId(), instruments_[static_cast<std::size_t>(index)]);
        };
        sine_.onClick = [this] { controller_.scanInstrument(plugins::bundledSine(), targetId()); };
        scan_.onClick = [this] {
            chooser_ = std::make_unique<juce::FileChooser>(juce::String::fromUTF8("VST3 악기 선택"), juce::File {}, "*.vst3");
            chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::canSelectDirectories,
                [safe = juce::Component::SafePointer(this)](const juce::FileChooser& chooser) {
                    if (safe && chooser.getResult().exists()) safe->controller_.scanInstrument(chooser.getResult());
                });
        };
        piano_.onClick = [this, &shortcuts] { pianoWindow_ = createPianoRollWindow(controller_, {}, shortcuts); };
        record_.onClick = [this] { beginInput(true); };
        listen_.onClick = [this] { beginInput(false); };
        recover_.setTooltip(juce::String::fromUTF8("입력 듣기를 끝내고 최근 30초의 연주를 새 MIDI 클립에 복원합니다."));
        recover_.onClick = [this] { controller_.recoverMidiPerformance(); };
        stop_.onClick = [this] { releaseKeys(); controller_.stopInput(); };
        export_.onClick = [this] {
            chooser_ = std::make_unique<juce::FileChooser>(juce::String::fromUTF8("보존 중인 MIDI 원본 내보내기"), controller_.folder());
            chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                [safe = juce::Component::SafePointer(this)](const juce::FileChooser& chooser) {
                    if (safe && chooser.getResult().isDirectory()) safe->controller_.exportMidiBackups(chooser.getResult());
                });
        };
        addAndMakeVisible(keyboard_); keyboard_.setAvailableRange(48, 84); keyboard_.setLowestVisibleKey(48);
        keyboard_.setKeyWidth(24); keyboard_.setOctaveForMiddleC(4);
        for (std::size_t index = 0; index < pads_.size(); ++index) {
            auto& pad = pads_[index];
            const auto pitch = project::firstDrumPadNote + static_cast<int>(index);
            padChoice_.addItem(juce::String(pitch) + " · " + drumPads[index], pitch);
            pad.setButtonText(drumPads[index]);
            pad.setTooltip("MIDI " + juce::String(pitch) + " · " + drumPads[index]);
            pad.setComponentID("drum-pad-" + juce::String(pitch));
            pad.canAssign = [this] { return assignPad_.isEnabled(); };
            pad.onAssign = [this, pitch](const juce::File& file) {
                padChoice_.setSelectedId(pitch, juce::dontSendNotification);
                controller_.assignPadSample(file, targetId(), pitch, controller_.snapshot());
            };
            pad.onClick = [this, pitch] {
                if (padChoice_.isEnabled()) padChoice_.setSelectedId(pitch, juce::sendNotificationSync);
            };
            pad.onStateChange = [this, index, pitch] {
                controller_.sendKeyboardNote(pitch, 0.8f, pads_[index].isDown(), KeyboardSource::pad);
            };
            addAndMakeVisible(pad);
        }
        addAndMakeVisible(padChoice_);
        padChoice_.setTitle(juce::String::fromUTF8("WAV를 배정할 패드"));
        padChoice_.setSelectedId(project::firstDrumPadNote, juce::dontSendNotification);
        addAndMakeVisible(assignPad_);
        addAndMakeVisible(clearPad_);
        assignPad_.onClick = [this] {
            const auto source = controller_.snapshot();
            const auto track = targetId();
            const auto note = padChoice_.getSelectedId();
            chooser_ = std::make_unique<juce::FileChooser>(juce::String::fromUTF8("패드에 배정할 WAV"), juce::File {}, "*.wav");
            chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                [safe = juce::Component::SafePointer(this), source, track, note](const juce::FileChooser& chooser) {
                    if (safe && chooser.getResult().existsAsFile())
                        safe->controller_.assignPadSample(chooser.getResult(), track, note, source);
                });
        };
        clearPad_.onClick = [this] { controller_.clearPadSample(targetId(), padChoice_.getSelectedId()); };

        addAndMakeVisible(status_); status_.setColour(juce::Label::textColourId, workspaceColours::secondary);
        record_.setColour(juce::TextButton::buttonColourId, workspaceColours::recordColour);
        recover_.setColour(juce::TextButton::buttonColourId, workspaceColours::accent);
        recover_.setColour(juce::TextButton::textColourOffId, workspaceColours::accentText);
        target_.onChange = [this] {
            const auto id = targetId();
            updateOverdub(*controller_.snapshot().project, id);
            if (selection_.select && !id.empty()) selection_.select(id);
        };
        updateTracks(false); timerCallback(); startTimerHz(5);
    }
    ~MidiInputPanel() override { stopTimer(); releaseKeys(); keys_.removeListener(this); }
    void paint(juce::Graphics& g) override
    {
        g.fillAll(workspaceColours::surface); g.setColour(workspaceColours::text);
        g.setFont(juce::FontOptions(22.0f)); g.drawText(juce::String::fromUTF8("미디 입력과 악기 녹음"), 24, 14, 650, 36, juce::Justification::centredLeft);
        g.setFont(workspaceColours::labelFont());
        const juce::String labels[] { juce::String::fromUTF8("입력 장치"), juce::String::fromUTF8("MIDI 트랙"), juce::String::fromUTF8("검사된 악기") };
        for (int index = 0; index < 3; ++index) g.drawText(labels[index], 24, 68 + index * 44, 110, 30, juce::Justification::centredLeft);
        g.setColour(workspaceColours::secondary);
        g.drawText(juce::String::fromUTF8("입력 퀀타이즈"), 24, 244, 110, 30, juce::Justification::centredLeft);
        g.drawText(juce::String::fromUTF8("녹음 대상"), 292, 244, 92, 30, juce::Justification::centredLeft);
        g.drawFittedText(juce::String::fromUTF8("화면 건반과 패드는 Ayotbi Keyboard를 선택하세요. 덧녹음은 클립 안에서 시작합니다."), 24, 286, 672, 32, juce::Justification::centredLeft, 2);
        g.drawText(juce::String::fromUTF8("드럼 패드 · MIDI 36~51"), 24, 490, 250, 22, juce::Justification::centredLeft);
    }
    void resized() override
    {
        input_.setBounds(144, 68, 552, 30); target_.setBounds(144, 112, 432, 30); newTrack_.setBounds(588, 112, 108, 30);
        instrument_.setBounds(144, 156, 432, 30); connect_.setBounds(588, 156, 108, 30);
        sine_.setBounds(144, 200, 216, 30); scan_.setBounds(372, 200, 204, 30); piano_.setBounds(588, 200, 108, 30);
        inputGrid_.setBounds(144, 244, 128, 30); overdub_.setBounds(388, 244, 308, 30);
        auto inputActions = juce::Rectangle<int>(24, 330, 672, 36);
        const int buttonWidth = (inputActions.getWidth() - 24) / 4;
        for (auto* action : { &record_, &listen_, &recover_ }) {
            action->setBounds(inputActions.removeFromLeft(buttonWidth));
            inputActions.removeFromLeft(8);
        }
        stop_.setBounds(inputActions);
        keyboard_.setBounds(24, 384, 672, 96);
        padChoice_.setBounds(269, 486, 180, 28);
        assignPad_.setBounds(455, 486, 135, 28);
        clearPad_.setBounds(596, 486, 100, 28);
        for (std::size_t index = 0; index < pads_.size(); ++index)
            pads_[index].setBounds(24 + static_cast<int>(index % 8) * 84, 518 + static_cast<int>(index / 8) * 40, 78, 34);
        export_.setBounds(24, 604, 174, 32); status_.setBounds(212, 592, 484, 64);
    }
    bool canStartInput() const override
    {
        return !controller_.busy() && !controller_.inputActive() && input_.getSelectedId() > 0 && !targetId().empty();
    }

    bool selectInputTrack(const project::Id& id) override
    {
        updateTracks(false);
        const auto found = std::find(targets_.begin(), targets_.end(), id);
        if (found == targets_.end()) return false;

        target_.setSelectedId(static_cast<int>(found - targets_.begin()) + 1, juce::dontSendNotification);
        updateOverdub(*controller_.snapshot().project, id);
        return true;
    }

    void beginInput(bool record) override
    {
        if (canStartInput()) start(record);
    }

private:
    project::Id targetId() const
    {
        const auto index = target_.getSelectedItemIndex();
        return index >= 0 && index < static_cast<int>(targets_.size()) ? targets_[static_cast<std::size_t>(index)] : project::Id {};
    }
    void start(bool record)
    {
        const auto index = input_.getSelectedItemIndex();
        if (index < 0 || index >= static_cast<int>(devices_.size())) return;

        project::MidiCaptureOptions options;
        if (record) {
            const auto source = controller_.snapshot();
            options.inputGrid = project::gridStep(*source.project,
                static_cast<project::GridDivision>(inputGrid_.getSelectedId())).value_or(project::Ticks {});
            const auto clip = overdub_.getSelectedItemIndex() - 1;
            if (clip >= 0 && clip < static_cast<int>(overdubIds_.size())) options.overdubClip = overdubIds_[static_cast<std::size_t>(clip)];
        }
        controller_.startMidiInput(devices_[static_cast<std::size_t>(index)].id, targetId(), record, std::move(options));
    }

    void updateOverdub(const project::Project& project, const project::Id& track)
    {
        const auto index = overdub_.getSelectedItemIndex() - 1;
        const auto current = index >= 0 && index < static_cast<int>(overdubIds_.size())
            ? overdubIds_[static_cast<std::size_t>(index)] : project::Id {};
        overdub_.clear(juce::dontSendNotification);
        overdubIds_.clear();
        overdub_.addItem(juce::String::fromUTF8("새 MIDI 클립"), 1);
        overdub_.setSelectedId(1, juce::dontSendNotification);

        std::vector<std::pair<project::Ticks, project::Id>> clips;
        for (const auto& [id, clip] : project.midiClips)
            if (clip.trackId == track) clips.emplace_back(clip.position, id);
        std::ranges::sort(clips);

        for (const auto& [position, id] : clips) {
            overdubIds_.push_back(id);
            const auto item = static_cast<int>(overdubIds_.size()) + 1;
            const auto& pattern = project.patterns.at(project.midiClips.at(id).patternId);
            overdub_.addItem(juce::String::fromUTF8("덧녹음 · ") + juce::String::fromUTF8("시작 박 ")
                + juce::String(1.0 + static_cast<double>(position.value) / project.ticksPerQuarter, 2)
                + juce::String::fromUTF8(" · 노트 ") + juce::String(static_cast<juce::int64>(pattern.notes.size())), item);
            if (current == id) overdub_.setSelectedId(item, juce::dontSendNotification);
        }

        for (const auto& item : inputDivisions)
            inputGrid_.setItemEnabled(static_cast<int>(item.first), project::gridStep(project, item.first).has_value());
        if (!inputGrid_.isItemEnabled(inputGrid_.getSelectedId()))
            inputGrid_.setSelectedId(static_cast<int>(project::GridDivision::off), juce::dontSendNotification);
    }
    void handleNoteOn(juce::MidiKeyboardState*, int, int pitch, float velocity) override
    {
        controller_.sendKeyboardNote(pitch, velocity, true, KeyboardSource::screen);
    }

    void handleNoteOff(juce::MidiKeyboardState*, int, int pitch, float) override
    {
        controller_.sendKeyboardNote(pitch, 0.0f, false, KeyboardSource::screen);
    }
    void releaseKeys()
    {
        controller_.releaseKeyboardNotes(KeyboardSource::screen);
        controller_.releaseKeyboardNotes(KeyboardSource::pad);
        keys_.reset();
    }
    void updateTracks(bool last)
    {
        const auto source = controller_.snapshot();
        const auto shared = selection_.track();
        if (!last && source.generation == generation_ && source.revision == revision_ && shared == lastTrackSelection_) return;
        const auto previous = shared != lastTrackSelection_ && !shared.empty() ? shared : targetId();
        lastTrackSelection_ = shared;
        target_.clear(juce::dontSendNotification);
        targets_.clear();
        for (const auto& id : source.project->trackOrder) {
            const auto& track = source.project->tracks.at(id);
            if (track.kind != project::TrackKind::midi) continue;
            targets_.push_back(id); target_.addItem(juce::String(track.name) + (controller_.hasTrackInstrument(id, source) ? juce::String::fromUTF8(" · 악기 연결됨") : juce::String::fromUTF8(" · 악기 없음")), static_cast<int>(targets_.size()));
            if (id == previous) target_.setSelectedId(static_cast<int>(targets_.size()), juce::dontSendNotification);
        }
        if (last || target_.getSelectedId() == 0) target_.setSelectedId(targets_.empty() ? 0 : (last ? static_cast<int>(targets_.size()) : 1), juce::dontSendNotification);
        if (last && !targets_.empty() && selection_.select) selection_.select(targets_.back());
        updateOverdub(*source.project, targetId());
        generation_ = source.generation; revision_ = source.revision;
    }
    void timerCallback() override
    {
        updateTracks(false);
        auto devices = controller_.midiDeviceChoices();
        const auto selectedInput = input_.getSelectedItemIndex() >= 0 && input_.getSelectedItemIndex() < static_cast<int>(devices_.size())
            ? devices_[static_cast<std::size_t>(input_.getSelectedItemIndex())].id : juce::String {};
        if (devices != devices_) {
            input_.clear(juce::dontSendNotification); devices_ = std::move(devices);
            for (std::size_t index = 0; index < devices_.size(); ++index) {
                input_.addItem(devices_[index].name, static_cast<int>(index + 1));
                if (devices_[index].id == selectedInput || (selectedInput.isEmpty() && devices_[index].name == "Ayotbi Keyboard")) input_.setSelectedId(static_cast<int>(index + 1), juce::dontSendNotification);
            }
        }
        const auto selectedInstrument = instrument_.getSelectedItemIndex() >= 0 && instrument_.getSelectedItemIndex() < static_cast<int>(instruments_.size())
            ? instruments_[static_cast<std::size_t>(instrument_.getSelectedItemIndex())] : std::string {};
        const auto descriptions = controller_.instruments();
        std::vector<std::string> identities;
        for (const auto& description : descriptions) identities.push_back(plugins::pluginIdentity(description));
        if (identities != instruments_) {
            instrument_.clear(juce::dontSendNotification); instruments_ = std::move(identities);
            for (std::size_t index = 0; index < descriptions.size(); ++index) {
                instrument_.addItem(descriptions[index].name, static_cast<int>(index + 1));
                if (instruments_[index] == selectedInstrument) instrument_.setSelectedId(static_cast<int>(index + 1), juce::dontSendNotification);
            }
            if (!instruments_.empty() && instrument_.getSelectedId() == 0) instrument_.setSelectedId(1, juce::dontSendNotification);
        }
        const bool available = !controller_.busy() && !controller_.inputActive();
        for (auto* button : { &newTrack_, &connect_, &scan_, &sine_, &record_, &listen_ }) button->setEnabled(available);
        for (auto* combo : { &input_, &target_, &instrument_, &inputGrid_ }) combo->setEnabled(available);
        overdub_.setEnabled(available && !overdubIds_.empty());
        recover_.setEnabled(controller_.canRecoverMidiPerformance());
        stop_.setEnabled(controller_.inputActive()); export_.setEnabled(available && controller_.hasPendingMidiBackup());
        piano_.setEnabled(available);
        const bool canPlay = controller_.performanceKeyboardAvailable();
        keyboard_.setEnabled(canPlay);
        const auto source = controller_.snapshot();
        const auto track = source.project->tracks.find(targetId());
        const auto* kit = track == source.project->tracks.end() ? nullptr : &track->second.drumPads;
        const bool canEditKit = available && !controller_.editingLocked() && kit && !track->second.frozen;
        padChoice_.setEnabled(canEditKit);
        assignPad_.setEnabled(canEditKit);
        clearPad_.setEnabled(canEditKit && kit->contains(padChoice_.getSelectedId()));
        for (std::size_t index = 0; index < pads_.size(); ++index) {
            const auto note = project::firstDrumPadNote + static_cast<int>(index);
            const auto label = kit && kit->contains(note) ? juce::String::fromUTF8(kit->at(note).name.c_str()) : juce::String(drumPads[index]);
            pads_[index].setButtonText(label);
            pads_[index].setTooltip("MIDI " + juce::String(note) + " · " + label);
            pads_[index].setEnabled(canPlay || canEditKit);
        }
        if (!canPlay) releaseKeys();
        status_.setText(controller_.status(), juce::dontSendNotification);
    }
    DesktopController& controller_;
    TrackSelection selection_;
    project::Id lastTrackSelection_;

    juce::ComboBox input_, target_, instrument_, inputGrid_, overdub_;
    juce::ComboBox padChoice_;
    juce::TextButton assignPad_ { juce::String::fromUTF8("WAV 배정") }, clearPad_ { juce::String::fromUTF8("배정 해제") };
    juce::MidiKeyboardState keys_;
    juce::MidiKeyboardComponent keyboard_;
    std::array<DrumPad, drumPads.size()> pads_;
    juce::TextButton newTrack_ { juce::String::fromUTF8("트랙 추가") }, connect_ { juce::String::fromUTF8("악기 연결") },
        scan_ { juce::String::fromUTF8("VST3 검사") }, sine_ { juce::String::fromUTF8("기본 사인파 악기 연결") },
        record_ { juce::String::fromUTF8("MIDI 녹음 시작") }, listen_ { juce::String::fromUTF8("MIDI 입력 듣기") }, stop_ { juce::String::fromUTF8("입력·녹음 정지") },
        recover_ { juce::String::fromUTF8("직전 연주 복원") }, export_ { juce::String::fromUTF8("보존 원본 내보내기") }, piano_ { juce::String::fromUTF8("피아노롤") };
    juce::Label status_;
    std::vector<MidiDeviceChoice> devices_;
    std::vector<project::Id> targets_, overdubIds_;
    std::vector<std::string> instruments_;
    project::Id generation_;
    project::Revision revision_ = std::numeric_limits<project::Revision>::max();
    std::unique_ptr<juce::FileChooser> chooser_;
    std::unique_ptr<juce::DialogWindow> pianoWindow_;
};

}

std::unique_ptr<juce::Component> createMidiInputPanel(DesktopController& controller, TrackSelection selection,
    const ShortcutSettings& shortcuts)
{
    return std::make_unique<MidiInputPanel>(controller, std::move(selection), shortcuts);
}

}
