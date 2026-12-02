#include "PianoRollPanel.h"
#include "GridSelector.h"
#include "project/TakeEdit.h"

#include <juce_audio_devices/juce_audio_devices.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include "WorkspaceColours.h"

namespace ayotbi::desktop {
namespace {

constexpr std::pair<project::Scale, const char*> scales[] {
    { project::Scale::major, "Major" },
    { project::Scale::naturalMinor, "Natural minor" },
    { project::Scale::harmonicMinor, "Harmonic minor" },
    { project::Scale::dorian, "Dorian" },
    { project::Scale::mixolydian, "Mixolydian" },
    { project::Scale::majorPentatonic, "Major pentatonic" },
    { project::Scale::minorPentatonic, "Minor pentatonic" }
};

juce::String keyRootName(int pitchClass)
{
    return juce::MidiMessage::getMidiNoteName(pitchClass, true, false, 4);
}

class NoteViewport final : public juce::Viewport {
public:
    std::function<void()> onScroll;
    void visibleAreaChanged(const juce::Rectangle<int>&) override { if (onScroll) onScroll(); }
};

class MidiControlEditor final : public juce::Component {
public:
    explicit MidiControlEditor(DesktopController& controller) : controller_(controller)
    {
        addAndMakeVisible(events_);
        events_.setTitle(juce::String::fromUTF8("MIDI 표현 이벤트"));
        events_.setTextWhenNothingSelected(juce::String::fromUTF8("MIDI 표현 이벤트"));
        events_.onChange = [this] {
            const auto* event = selected();
            if (!event) return;

            fields_[0].setText(juce::String(static_cast<juce::int64>(event->second.position.value)), false);
            fields_[1].setText(juce::String(event->second.controller), false);
            fields_[2].setText(juce::String(event->second.value), false);
        };

        const char* captions[] { "패턴 위치 (틱)", "CC 번호 (-1: 벤드)", "값 (CC 0~127)" };
        for (int index = 0; index < 3; ++index) {
            auto& field = fields_[index];
            addAndMakeVisible(labels_[index]);
            addAndMakeVisible(field);
            labels_[index].setText(juce::String::fromUTF8(captions[index]), juce::dontSendNotification);
            field.setTitle(juce::String::fromUTF8(captions[index]));
            field.setInputRestrictions(19, "-0123456789");
        }
        fields_[0].setText("0", false);
        fields_[1].setText("64", false);
        fields_[2].setText("127", false);
        fields_[2].setTooltip(juce::String::fromUTF8("피치벤드 0~16383, 중앙 8192"));
        for (auto* button : { &add_, &apply_, &erase_ }) addAndMakeVisible(button);

        add_.onClick = [this] { submit(project::PutMode::create); };
        apply_.onClick = [this] { submit(project::PutMode::replace); };
        erase_.onClick = [this] {
            if (const auto* event = selected()) controller_.editMidi(project::EraseMidiControl { clip_, event->first }, source_);
        };
        addAndMakeVisible(status_);
    }

    void refresh(const project::ProjectSnapshot& source, const project::Id& clip, bool editable)
    {
        const auto found = source.project->midiClips.find(clip);
        const bool available = found != source.project->midiClips.end();
        if (clip_ != clip || source_.generation != source.generation || source_.revision != source.revision) {
            const auto old = selected();
            const auto previous = old && clip_ == clip && source_.generation == source.generation ? old->first : project::Id {};
            clip_ = clip;
            source_ = source;
            controls_.clear();
            events_.clear(juce::dontSendNotification);
            if (available) {
                const auto& controls = source.project->patterns.at(found->second.patternId).controls;
                controls_.assign(controls.begin(), controls.end());
                std::stable_sort(controls_.begin(), controls_.end(), [](const auto& a, const auto& b) {
                    return std::pair { a.second.position, a.second.order } < std::pair { b.second.position, b.second.order };
                });
                for (const auto& [id, control] : controls_) {
                    const auto label = control.controller == -1 ? juce::String::fromUTF8("피치벤드") : "CC " + juce::String(control.controller);
                    events_.addItem(label + " · " + juce::String(control.value) + " @ "
                        + juce::String(static_cast<juce::int64>(control.position.value)), events_.getNumItems() + 1);
                    if (id == previous) events_.setSelectedId(events_.getNumItems(), juce::sendNotificationSync);
                }
            }
        }

        add_.setEnabled(editable && available);
        apply_.setEnabled(editable && selected());
        erase_.setEnabled(editable && selected());
    }

    void resized() override
    {
        events_.setBounds(0, 22, 230, 30);
        for (int index = 0; index < 3; ++index) {
            const int left = 244 + 120 * index;
            labels_[index].setBounds(left, 0, 118, 21);
            fields_[index].setBounds(left, 22, 108, 30);
        }
        add_.setBounds(610, 22, 104, 30);
        apply_.setBounds(726, 22, 104, 30);
        erase_.setBounds(842, 22, 104, 30);
        status_.setBounds(0, 54, 948, 20);
    }

private:
    const std::pair<project::Id, project::MidiControl>* selected() const
    {
        const auto index = events_.getSelectedItemIndex();
        return index >= 0 && static_cast<std::size_t>(index) < controls_.size() ? &controls_[static_cast<std::size_t>(index)] : nullptr;
    }

    void submit(project::PutMode mode)
    {
        const auto* event = selected();
        if (mode == project::PutMode::replace && !event) return;

        project::MidiControl control;
        const auto read = [](const juce::TextEditor& field, auto& value) {
            const auto input = field.getText().toStdString();
            const auto result = std::from_chars(input.data(), input.data() + input.size(), value);
            return result.ec == std::errc {} && result.ptr == input.data() + input.size();
        };
        if (!read(fields_[0], control.position.value) || !read(fields_[1], control.controller) || !read(fields_[2], control.value)) {
            status_.setText(juce::String::fromUTF8("위치, CC 번호, 값을 정수로 입력해주세요."), juce::dontSendNotification);
            return;
        }
        if (mode == project::PutMode::replace) {
            control.order = event->second.order;
        } else {
            for (const auto& item : controls_)
                if (item.second.position == control.position && item.second.order < std::numeric_limits<int>::max())
                    control.order = std::max(control.order, item.second.order + 1);
        }

        const auto id = mode == project::PutMode::create ? juce::Uuid().toString().toStdString() : event->first;
        status_.setText({}, juce::dontSendNotification);
        controller_.editMidi(project::SetMidiControl { clip_, id, control, mode }, source_);
    }

    DesktopController& controller_;
    project::ProjectSnapshot source_;
    project::Id clip_;
    std::vector<std::pair<project::Id, project::MidiControl>> controls_;
    juce::ComboBox events_;
    juce::TextEditor fields_[3];
    juce::Label labels_[3], status_;
    juce::TextButton add_ { juce::String::fromUTF8("이벤트 추가") },
        apply_ { juce::String::fromUTF8("선택 이벤트 적용") }, erase_ { juce::String::fromUTF8("이벤트 삭제") };
};

class PianoRollPanel final : public juce::Component, private juce::Timer, private juce::MidiInputCallback {
public:
    PianoRollPanel(DesktopController& controller, project::Id clip, std::set<project::Id> comparison = {},
        const ShortcutSettings& shortcuts = ShortcutSettings::defaults())
        : controller_(controller), roll_(controller, shortcuts), comparison_(std::move(comparison))
    {
        setWantsKeyboardFocus(true);
        setSize(1000, 520);
        getProperties().set("detailFlexible", true);
        getProperties().set("detailMinimumHeight", 260);
        addAndMakeVisible(controls_);
        roll_.setClip(std::move(clip));
        roll_.setComparisonClips(comparison_);
        addAndMakeVisible(viewport_); viewport_.setViewedComponent(&roll_, false); viewport_.setScrollBarsShown(true, true);
        viewport_.setScrollOnDragMode(juce::Viewport::ScrollOnDragMode::never);
        viewport_.onScroll = [this] { repaint(ruler_); };
        for (auto* combo : { &target_, &clips_ }) addAndMakeVisible(combo);
        addAndMakeVisible(grid_);
        addAndMakeVisible(musicalKey_);
        addAndMakeVisible(fold_);
        addAndMakeVisible(stepInput_);
        stepInput_.setTooltip(juce::String::fromUTF8("정지 상태에서 음이름을 클릭하거나 MIDI 건반을 눌렀다 놓으면 다음 격자로 이동합니다."));
        stepInput_.onClick = [this] {
            roll_.setStepInput(stepInput_.getToggleState());
            stepStatus_.clear();
            timerCallback();
        };
        addAndMakeVisible(stepDevice_);
        stepDevice_.setTitle(juce::String::fromUTF8("스텝 입력 MIDI 건반"));
        stepDevice_.setTextWhenNothingSelected(juce::String::fromUTF8("MIDI 건반 선택"));
        stepDevice_.setTextWhenNoChoicesAvailable(juce::String::fromUTF8("연결된 MIDI 건반 없음"));
        stepDevice_.onChange = [this] {
            stepStatus_.clear();
            timerCallback();
        };
        refreshStepDevices();
        stepDeviceChanges_ = juce::MidiDeviceListConnection::make([this] { refreshStepDevices(); });
        musicalKey_.setTooltip(juce::String::fromUTF8("프로젝트에 저장할 기준음과 음계를 고릅니다."));
        fold_.setTooltip(juce::String::fromUTF8("음계와 클립에서 사용 중인 음높이만 표시합니다."));
        musicalKey_.onClick = [this] { showMusicalKey(); };
        fold_.onClick = [this] {
            const auto focus = roll_.pitchAtY(viewport_.getViewPositionY() + viewport_.getViewHeight() / 2);
            roll_.setFolded(fold_.getToggleState());
            viewport_.setViewPosition(viewport_.getViewPositionX(), std::max(0, roll_.yForPitch(focus) - viewport_.getViewHeight() / 2));
        };
        target_.setTitle(juce::String::fromUTF8("새 클립의 MIDI 트랙")); clips_.setTitle(juce::String::fromUTF8("편집할 MIDI 클립"));
        clips_.onChange = [this] {
            const auto index = clips_.getSelectedItemIndex();
            if (index >= 0 && index < static_cast<int>(clipIds_.size())) { roll_.setClip(clipIds_[static_cast<std::size_t>(index)]); refreshInspector(); }
        };
        for (auto* button : { &track_, &newClip_, &all_, &quantize_, &erase_, &add_, &apply_, &undo_, &redo_, &play_ }) addAndMakeVisible(button);
        for (auto* button : { &importMidi_, &exportMidi0_, &exportMidi1_ }) addAndMakeVisible(button);
        importMidi_.onClick = [this] { chooseMidiFile({}); };
        exportMidi0_.onClick = [this] { chooseMidiFile(0); };
        exportMidi1_.onClick = [this] { chooseMidiFile(1); };
        exportMidi0_.setTooltip(juce::String::fromUTF8("전체 MIDI 트랙을 채널별로 나눠 하나의 트랙으로 내보냅니다."));
        exportMidi1_.setTooltip(juce::String::fromUTF8("전체 MIDI 트랙을 분리해 내보냅니다."));
        track_.onClick = [this] { controller_.addMidiTrack(); refreshLists(true); };
        newClip_.onClick = [this] { createClip(); };
        all_.onClick = [this] { roll_.selectAll(); }; quantize_.onClick = [this] { roll_.showQuantizeOptions(); };
        erase_.onClick = [this] { roll_.deleteSelected(); };
        add_.onClick = [this] { submitNote(true); }; apply_.onClick = [this] { submitNote(false); };
        undo_.onClick = [this] { controller_.execute(project::Undo {}); timerCallback(); };
        redo_.onClick = [this] { controller_.execute(project::Redo {}); timerCallback(); };
        play_.onClick = [this] { controller_.playPause(); };
        const juce::String names[] { juce::String::fromUTF8("패턴 시작 박"), juce::String::fromUTF8("노트 길이 (박)"), juce::String::fromUTF8("음높이 0~127"), juce::String::fromUTF8("벨로시티 1~127") };
        for (int index = 0; index < 4; ++index) {
            addAndMakeVisible(fields_[index]); fields_[index].setTooltip(names[index]); fields_[index].setTitle(names[index]); fields_[index].setInputRestrictions(24, index < 2 ? "0123456789." : "0123456789");
            fields_[index].onReturnKey = [this] { submitNote(false); };
            addAndMakeVisible(labels_[index]); labels_[index].setText(names[index], juce::dontSendNotification);
            labels_[index].setColour(juce::Label::textColourId, workspaceColours::secondary);
        }
        fields_[0].setText("1"); fields_[1].setText("1"); fields_[2].setText("60"); fields_[3].setText("100");
        for (auto* label : { &shared_, &status_ }) { addAndMakeVisible(label); label->setColour(juce::Label::textColourId, workspaceColours::secondary); }
        for (auto& label : labels_) label.setFont(workspaceColours::captionFont());
        shared_.setFont(workspaceColours::bodyFont());
        // Undo, redo, playback and status live in the control bar, menu and status bar.
        for (auto* duplicate : std::initializer_list<juce::Component*> { &undo_, &redo_, &play_, &status_ }) duplicate->setVisible(false);
        all_.setTooltip(juce::String::fromUTF8("클립의 모든 노트를 선택합니다."));
        quantize_.setTooltip(juce::String::fromUTF8("선택 노트의 퀀타이즈, 스윙, 그루브를 설정합니다."));
        newClip_.setTooltip(juce::String::fromUTF8("재생 위치에 4마디 MIDI 클립을 만듭니다."));
        roll_.onSelection = [this] { refreshInspector(); };
        refreshLists(false); timerCallback(); startTimerHz(10);
        viewport_.setViewPosition(0, (127 - 72) * PianoRoll::rowHeight);
    }
    void focusGained(FocusChangeType) override { roll_.grabKeyboardFocus(); }

    ~PianoRollPanel() override
    {
        stopTimer();
        stepDeviceChanges_.reset();
        closeStepInput();
        roll_.onSelection = {};
        viewport_.setViewedComponent(nullptr, false);
    }
    void paint(juce::Graphics& g) override
    {
        g.fillAll(workspaceColours::surface);
        roll_.paintRuler(g, ruler_, viewport_.getViewPositionX());
    }
    void resized() override
    {
        const auto row = [](juce::Rectangle<int>& area, std::initializer_list<std::pair<juce::Component*, int>> items) {
            for (const auto& [component, width] : items) {
                component->setBounds(area.removeFromLeft(juce::jmin(width, area.getWidth())));
                area.removeFromLeft(6);
            }
        };
        auto area = getLocalBounds().reduced(12, 6);
        auto top = area.removeFromTop(workspaceColours::controlHeight);
        row(top, { { &clips_, 220 }, { &target_, 150 }, { &track_, 80 }, { &newClip_, 128 }, { &importMidi_, 106 },
            { &exportMidi0_, 90 }, { &exportMidi1_, 90 } });
        area.removeFromTop(6);
        auto scale = area.removeFromTop(workspaceColours::controlHeight);
        row(scale, { { &musicalKey_, 185 }, { &fold_, 75 }, { &stepInput_, 114 }, { &stepDevice_, 184 } });
        shared_.setBounds(scale);
        area.removeFromTop(6);

        const bool roomForControls = area.getHeight() >= 420;
        controls_.setVisible(roomForControls);
        if (roomForControls) {
            controls_.setBounds(area.removeFromBottom(76));
            area.removeFromBottom(6);
        }
        auto edit = area.removeFromBottom(workspaceColours::controlHeight);
        area.removeFromBottom(4);
        auto names = area.removeFromBottom(16);
        for (int index = 0; index < 4; ++index) {
            labels_[index].setBounds(names.removeFromLeft(96));
            names.removeFromLeft(6);
            fields_[index].setBounds(edit.removeFromLeft(96));
            edit.removeFromLeft(6);
        }
        row(edit, { { &add_, 84 }, { &apply_, 112 }, { &grid_, 120 }, { &all_, 84 }, { &quantize_, 112 }, { &erase_, 84 } });
        area.removeFromBottom(6);

        ruler_ = area.removeFromTop(24).withX(0).withWidth(getWidth());
        viewport_.setBounds(area.withX(0).withWidth(getWidth()));
    }
private:
    void showMusicalKey()
    {
        const auto source = controller_.snapshot();
        auto* dialog = new juce::AlertWindow(juce::String::fromUTF8("프로젝트 조성"), {},
            juce::MessageBoxIconType::NoIcon, getTopLevelComponent());
        juce::StringArray roots { juce::String::fromUTF8("설정 안 함") };
        for (int root = 0; root < 12; ++root) roots.add(keyRootName(root));

        juce::StringArray names;
        for (const auto& [scale, label] : scales) {
            (void)scale;
            names.add(label);
        }
        dialog->addComboBox("root", roots, juce::String::fromUTF8("기준음"));
        dialog->addComboBox("scale", names, juce::String::fromUTF8("음계"));
        auto* rootChoice = dialog->getComboBoxComponent("root");
        auto* scaleChoice = dialog->getComboBoxComponent("scale");
        const auto& key = source.project->musicalKey;
        rootChoice->setSelectedItemIndex(key ? key->root + 1 : 0, juce::dontSendNotification);
        scaleChoice->setSelectedItemIndex(0, juce::dontSendNotification);
        if (key) {
            for (std::size_t index = 0; index < std::size(scales); ++index)
                if (scales[index].first == key->scale)
                    scaleChoice->setSelectedItemIndex(static_cast<int>(index), juce::dontSendNotification);
        }
        rootChoice->onChange = [rootChoice, scaleChoice] { scaleChoice->setEnabled(rootChoice->getSelectedItemIndex() > 0); };
        rootChoice->onChange();

        dialog->addButton(juce::String::fromUTF8("적용"), 1, juce::KeyPress(juce::KeyPress::returnKey));
        dialog->addButton(juce::String::fromUTF8("취소"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
        dialog->enterModalState(true, juce::ModalCallbackFunction::create(
            [safe = juce::Component::SafePointer(this), source, rootChoice, scaleChoice](int choice) {
                if (choice != 1 || !safe) return;

                const auto latest = safe->controller_.snapshot();
                if (latest.generation != source.generation || latest.project->musicalKey != source.project->musicalKey)
                    return;

                std::optional<project::MusicalKey> key;
                const auto root = rootChoice->getSelectedItemIndex() - 1;
                const auto index = scaleChoice->getSelectedItemIndex();
                if (root >= 0 && index >= 0)
                    key = project::MusicalKey { root, scales[static_cast<std::size_t>(index)].first };

                if (key != latest.project->musicalKey)
                    safe->controller_.execute(project::Apply { { project::SetMusicalKey { key } } });
            }), true);
    }

    void chooseMidiFile(std::optional<int> format)
    {
        const auto title = format ? juce::String::fromUTF8("MIDI 내보내기 · Type ") + juce::String(*format)
                                  : juce::String::fromUTF8("MIDI 가져오기");
        const auto initial = format ? controller_.folder().getChildFile("song.mid") : controller_.folder();
        fileChooser_ = std::make_unique<juce::FileChooser>(title, initial, "*.mid;*.midi");
        const auto mode = format ? juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting
                                 : juce::FileBrowserComponent::openMode;
        fileChooser_->launchAsync(mode | juce::FileBrowserComponent::canSelectFiles,
            [safe = juce::Component::SafePointer(this), format](const juce::FileChooser& chooser) {
                if (!safe || chooser.getResult() == juce::File {}) return;

                const auto file = chooser.getResult();
                if (format) safe->controller_.exportMidiFile(file, *format);
                else safe->controller_.importMidiFile(file);
            });
    }

    bool isComparing(const project::Project& project) const
    {
        return std::ranges::count_if(comparison_, [&](const auto& id) { return project.midiClips.contains(id); }) > 1;
    }

    void refreshLists(bool lastTrack)
    {
        const auto source = controller_.snapshot();
        if (!lastTrack && generation_ == source.generation && revision_ == source.revision) return;
        const auto previousTrack = target_.getSelectedItemIndex() >= 0 && target_.getSelectedItemIndex() < static_cast<int>(trackIds_.size())
            ? trackIds_[static_cast<std::size_t>(target_.getSelectedItemIndex())] : project::Id {};
        target_.clear(juce::dontSendNotification); trackIds_.clear();
        for (const auto& id : source.project->trackOrder) if (source.project->tracks.at(id).kind == project::TrackKind::midi) {
            trackIds_.push_back(id); target_.addItem(juce::String(source.project->tracks.at(id).name), static_cast<int>(trackIds_.size()));
            if (id == previousTrack) target_.setSelectedId(static_cast<int>(trackIds_.size()), juce::dontSendNotification);
        }
        if (lastTrack || target_.getSelectedId() == 0) target_.setSelectedId(trackIds_.empty() ? 0 : (lastTrack ? static_cast<int>(trackIds_.size()) : 1), juce::dontSendNotification);
        clips_.clear(juce::dontSendNotification); clipIds_.clear();
        const auto comparable = isComparing(*source.project);
        for (const auto& [id, clip] : source.project->midiClips) {
            if (comparable && !comparison_.contains(id)) continue;

            clipIds_.push_back(id); clips_.addItem(juce::String(source.project->tracks.at(clip.trackId).name) + " @ "
                + juce::String(static_cast<double>(clip.position.value) / source.project->ticksPerQuarter + 1, 2), static_cast<int>(clipIds_.size()));
            if (id == roll_.clipId()) clips_.setSelectedId(static_cast<int>(clipIds_.size()), juce::dontSendNotification);
        }
        if (clips_.getSelectedId() == 0 && !clipIds_.empty()) { clips_.setSelectedId(1, juce::dontSendNotification); roll_.setClip(clipIds_.front()); }
        if (clipIds_.empty()) roll_.setClip({});
        generation_ = source.generation; revision_ = source.revision;
    }
    void createClip()
    {
        const auto index = target_.getSelectedItemIndex(); if (index < 0 || index >= static_cast<int>(trackIds_.size())) return;
        const auto source = controller_.snapshot(); const auto position = project::ticksAtSeconds(*source.project, controller_.positionSeconds());
        if (!position) return;
        const auto id = juce::Uuid().toString().toStdString();
        if (controller_.editMidi(project::CreateMidiClip { id, juce::Uuid().toString().toStdString(), trackIds_[static_cast<std::size_t>(index)], controller_.snapArrangementPosition(*source.project, *position),
            { static_cast<std::int64_t>(source.project->ticksPerQuarter) * 16 } }, source)) { roll_.setClip(id); refreshLists(false); }
    }
    void refreshInspector()
    {
        const auto source = controller_.snapshot(); const auto clip = source.project->midiClips.find(roll_.clipId());
        if (clip == source.project->midiClips.end()) { shown_.reset(); shownId_.clear(); shared_.setText({}, juce::dontSendNotification); return; }
        const auto& pattern = source.project->patterns.at(clip->second.patternId);
        int references = 0;
        for (const auto& [id, item] : source.project->midiClips) { (void)id; if (item.patternId == clip->second.patternId) ++references; }
        auto info = juce::String(static_cast<int>(pattern.notes.size())) + juce::String::fromUTF8(" 노트");
        if (isComparing(*source.project))
            info += juce::String::fromUTF8(" · 윤곽선은 비교 클립");
        if (references > 1)
            info += juce::String::fromUTF8(" · 같은 패턴 ") + juce::String(references) + juce::String::fromUTF8("개에 반영");
        shared_.setText(info, juce::dontSendNotification);
        if (roll_.selectedNotes().size() != 1 || !pattern.notes.contains(*roll_.selectedNotes().begin())) { shown_.reset(); shownId_.clear(); return; }
        const auto& id = *roll_.selectedNotes().begin(); const auto& note = pattern.notes.at(id);
        if (!shown_ || *shown_ != note || shownId_ != id) {
            fields_[0].setText(juce::String(static_cast<double>(note.position.value) / source.project->ticksPerQuarter + 1, 6), false);
            fields_[1].setText(juce::String(static_cast<double>(note.length.value) / source.project->ticksPerQuarter, 6), false);
            fields_[2].setText(juce::String(note.pitch), false); fields_[3].setText(juce::String(note.velocity), false);
            shown_ = note; shownId_ = id;
        }
    }
    void submitNote(bool add)
    {
        const auto source = controller_.snapshot();
        if (!source.project->midiClips.contains(roll_.clipId())) return;
        const auto numeric = [](const juce::String& text) {
            return !text.removeCharacters(".").isEmpty() && text.containsOnly("0123456789.") && text.indexOfChar('.') == text.lastIndexOfChar('.');
        };
        for (const auto& field : fields_) if (!numeric(field.getText())) { status_.setText(juce::String::fromUTF8("노트 값은 범위에 맞는 숫자로 입력해주세요."), juce::dontSendNotification); return; }
        const long double position = (fields_[0].getText().getDoubleValue() - 1) * source.project->ticksPerQuarter;
        const long double length = fields_[1].getText().getDoubleValue() * source.project->ticksPerQuarter;
        const auto pitch = fields_[2].getText().getDoubleValue(), velocity = fields_[3].getText().getDoubleValue();
        if (!std::isfinite(position) || !std::isfinite(length) || position < 0 || length < 1
            || position >= static_cast<long double>(std::numeric_limits<std::int64_t>::max())
            || !fields_[2].getText().containsOnly("0123456789") || !fields_[3].getText().containsOnly("0123456789")
            || !std::isfinite(pitch) || !std::isfinite(velocity) || length >= static_cast<long double>(std::numeric_limits<std::int64_t>::max()) || pitch < 0 || pitch > 127 || velocity < 1 || velocity > 127) {
            status_.setText(juce::String::fromUTF8("시작 박은 1 이상, 길이는 1틱 이상, 음높이는 0~127, 벨로시티는 1~127입니다."), juce::dontSendNotification); return;
        }
        project::Note note { { static_cast<std::int64_t>(std::round(position)) }, { static_cast<std::int64_t>(std::round(length)) }, static_cast<int>(pitch), static_cast<int>(velocity) };
        const auto id = add ? juce::Uuid().toString().toStdString() : shownId_;
        if (id.empty()) return;
        const bool accepted = add ? controller_.editMidi(project::AddMidiNote { roll_.clipId(), id, note }, source)
            : controller_.editMidi(project::ReplaceMidiNotes { roll_.clipId(), { { id, note } } }, source);
        if (accepted) { roll_.selectNotes({ id }); roll_.refresh(); refreshInspector(); }
    }
    void handleIncomingMidiMessage(juce::MidiInput*, const juce::MidiMessage& message) override
    {
        stepCapture_.push(message);
    }

    [[nodiscard]] juce::String selectedStepDevice() const
    {
        const auto index = stepDevice_.getSelectedItemIndex();
        return juce::isPositiveAndBelow(index, stepDevices_.size()) ? stepDevices_[index].identifier : juce::String {};
    }

    void refreshStepDevices()
    {
        const auto previous = selectedStepDevice();
        stepDevices_ = juce::MidiInput::getAvailableDevices();
        stepDevice_.clear(juce::dontSendNotification);
        for (int index = 0; index < stepDevices_.size(); ++index) {
            stepDevice_.addItem(stepDevices_[index].name, index + 1);
            if (previous == stepDevices_[index].identifier)
                stepDevice_.setSelectedId(index + 1, juce::dontSendNotification);
        }
        if (previous.isNotEmpty() && selectedStepDevice() != previous) {
            closeStepInput();
            stepStatus_ = juce::String::fromUTF8("MIDI 건반 연결이 끊겼습니다.");
        }
    }

    struct StepContext {
        project::Id generation, clip;
        project::Revision revision;
        std::optional<project::Ticks> cursor;
        bool operator==(const StepContext&) const = default;
    };

    StepContext stepContext() const
    {
        const auto source = controller_.snapshot();
        return { source.generation, roll_.clipId(), source.revision,
            project::ticksAtSeconds(*source.project, controller_.positionSeconds()) };
    }

    void closeStepInput()
    {
        if (stepPort_) stepPort_->stop();
        stepPort_.reset();
        stepCapture_.discard();
        stepContext_.reset();
    }

    void readStepInput(bool enabled)
    {
        const auto selected = enabled ? selectedStepDevice() : juce::String {};
        const auto connected = stepPort_ ? stepPort_->getIdentifier() : juce::String {};
        if (selected != connected) {
            closeStepInput();
            if (selected.isNotEmpty()) {
                stepPort_ = juce::MidiInput::openDevice(selected, this);
                if (stepPort_) {
                    stepPort_->start();
                } else {
                    stepStatus_ = juce::String::fromUTF8("MIDI 건반을 열지 못했습니다. 연결을 확인하고 다시 선택하세요.");
                    stepDevice_.setSelectedId(0, juce::dontSendNotification);
                }
            }
        }
        if (!stepPort_) return;

        const auto current = stepContext();
        if (stepContext_ && *stepContext_ != current) stepCapture_.discard();

        const bool read = stepCapture_.readChords([this](std::span<const MidiStepNote> chord) {
            stepStatus_.clear();
            roll_.insertStepChord(chord);
        });
        if (!read) stepStatus_ = juce::String::fromUTF8("MIDI 입력이 한꺼번에 들어왔습니다. 건반을 놓고 다시 연주하세요.");
        stepContext_ = stepContext();
    }

    void timerCallback() override
    {
        refreshLists(false); grid_.refresh(); roll_.refresh(); refreshInspector();
        const bool available = !controller_.busy() && !controller_.inputActive() && !controller_.editingLocked();
        importMidi_.setEnabled(available);
        const auto source = controller_.snapshot();
        musicalKey_.setEnabled(available && !controller_.automationRecording());
        auto keyLabel = juce::String::fromUTF8("프로젝트 조성…");
        if (const auto& key = source.project->musicalKey) {
            for (const auto& [scale, name] : scales) {
                if (scale == key->scale) {
                    keyLabel = keyRootName(key->root) + " " + name + juce::String::fromUTF8("…");
                    break;
                }
            }
        }
        musicalKey_.setButtonText(keyLabel);
        const bool hasMidi = !source.project->midiClips.empty()
            || std::any_of(source.project->takeGroups.begin(), source.project->takeGroups.end(), [](const auto& item) {
                return !item.second.midiTakes.empty();
            });
        exportMidi0_.setEnabled(available && hasMidi);
        exportMidi1_.setEnabled(exportMidi0_.isEnabled());
        controls_.refresh(source, roll_.clipId(), available);
        const bool hasClip = source.project->midiClips.contains(roll_.clipId());
        const auto stepAvailable = available && hasClip && !controller_.playing() && !controller_.automationRecording();
        stepInput_.setEnabled(stepAvailable);
        stepDevice_.setEnabled(stepAvailable && stepInput_.getToggleState() && !stepDevices_.isEmpty());
        readStepInput(stepAvailable && stepInput_.getToggleState() && isShowing());
        track_.setEnabled(available);
        newClip_.setEnabled(available && !isComparing(*source.project));
        for (auto* button : { &add_, &all_ }) button->setEnabled(available && hasClip);
        const bool hasSelection = !roll_.selectedNotes().empty();
        erase_.setEnabled(available && hasSelection);
        quantize_.setEnabled(available && hasSelection && roll_.snapStep(*source.project).value > 0);
        apply_.setEnabled(available && shown_.has_value());
        undo_.setEnabled(!controller_.inputActive() && controller_.canUndo()); redo_.setEnabled(!controller_.inputActive() && controller_.canRedo());
        roll_.setEnabled(!controller_.inputActive());
        play_.setButtonText(controller_.playing() ? juce::String::fromUTF8("정지") : juce::String::fromUTF8("재생"));
        const auto visibleStatus = stepStatus_.isEmpty() ? controller_.status() : stepStatus_;
        if (observedStatus_ != visibleStatus) {
            observedStatus_ = visibleStatus;
            status_.setText(visibleStatus, juce::dontSendNotification);
        }
    }
    DesktopController& controller_;
    PianoRoll roll_;
    std::set<project::Id> comparison_;
    juce::Rectangle<int> ruler_;
    MidiControlEditor controls_ { controller_ };
    NoteViewport viewport_;
    juce::ComboBox target_, clips_, stepDevice_;
    MidiStepCapture stepCapture_;
    juce::Array<juce::MidiDeviceInfo> stepDevices_;
    juce::MidiDeviceListConnection stepDeviceChanges_;
    std::unique_ptr<juce::MidiInput> stepPort_;
    std::optional<StepContext> stepContext_;
    juce::String stepStatus_;
    GridSelector grid_ { controller_ };
    juce::TextButton musicalKey_ { juce::String::fromUTF8("프로젝트 조성…") };
    juce::ToggleButton fold_ { "Fold" }, stepInput_ { juce::String::fromUTF8("스텝 입력") };
    juce::TextEditor fields_[4]; juce::Label labels_[4], shared_, status_;
    juce::TextButton track_ { juce::String::fromUTF8("트랙 추가") }, newClip_ { juce::String::fromUTF8("현재 위치에 4마디") },
        all_ { juce::String::fromUTF8("전체 선택") }, quantize_ { juce::String::fromUTF8("퀀타이즈…") }, erase_ { juce::String::fromUTF8("선택 삭제") },
        add_ { juce::String::fromUTF8("노트 추가") }, apply_ { juce::String::fromUTF8("선택 노트 적용") },
        undo_ { juce::String::fromUTF8("실행 취소") }, redo_ { juce::String::fromUTF8("다시 실행") }, play_ { juce::String::fromUTF8("재생") };
    juce::TextButton importMidi_ { juce::String::fromUTF8("MIDI 가져오기") },
        exportMidi0_ { juce::String::fromUTF8("Type 0 저장") }, exportMidi1_ { juce::String::fromUTF8("Type 1 저장") };
    std::unique_ptr<juce::FileChooser> fileChooser_;
    std::vector<project::Id> trackIds_, clipIds_;
    project::Id generation_, shownId_;
    project::Revision revision_ = std::numeric_limits<project::Revision>::max();
    std::optional<project::Note> shown_;
    juce::String observedStatus_;
};
class PianoRollWindow final : public juce::DialogWindow {
public:
    PianoRollWindow(DesktopController& controller, project::Id clip, const ShortcutSettings& shortcuts)
        : DialogWindow(juce::String::fromUTF8("피아노롤"), workspaceColours::surface, true)
    {
        setUsingNativeTitleBar(true);
        setContentOwned(new PianoRollPanel(controller, std::move(clip), {}, shortcuts), true);
        centreWithSize(getWidth(), getHeight());
        setVisible(true);
    }
    void closeButtonPressed() override { setVisible(false); }
};
}
std::unique_ptr<juce::Component> createPianoRollPanel(DesktopController& controller, project::Id clip,
    std::set<project::Id> comparison, const ShortcutSettings& shortcuts)
{
    return std::make_unique<PianoRollPanel>(controller, std::move(clip), std::move(comparison), shortcuts);
}

std::unique_ptr<juce::DialogWindow> createPianoRollWindow(DesktopController& controller, project::Id clip,
    const ShortcutSettings& shortcuts)
{
    return std::make_unique<PianoRollWindow>(controller, std::move(clip), shortcuts);
}
}
