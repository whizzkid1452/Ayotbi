#include "PianoRollPanel.h"
#include <cmath>
#include <limits>

namespace ayotbi::desktop {
namespace {
class NoteViewport final : public juce::Viewport {
public:
    std::function<void()> onScroll;
    void visibleAreaChanged(const juce::Rectangle<int>&) override { if (onScroll) onScroll(); }
};

class PianoRollPanel final : public juce::Component, private juce::Timer {
public:
    PianoRollPanel(DesktopController& controller, project::Id clip) : controller_(controller), roll_(controller)
    {
        setSize(1000, 650); roll_.setClip(std::move(clip));
        addAndMakeVisible(viewport_); viewport_.setViewedComponent(&roll_, false); viewport_.setScrollBarsShown(true, true);
        viewport_.setScrollOnDragMode(juce::Viewport::ScrollOnDragMode::never);
        viewport_.onScroll = [this] { repaint(0, 146, 1000, 28); };
        for (auto* combo : { &target_, &clips_, &grid_ }) addAndMakeVisible(combo);
        target_.setTitle(juce::String::fromUTF8("새 클립의 MIDI 트랙")); clips_.setTitle(juce::String::fromUTF8("편집할 MIDI 클립"));
        clips_.onChange = [this] {
            const auto index = clips_.getSelectedItemIndex();
            if (index >= 0 && index < static_cast<int>(clipIds_.size())) { roll_.setClip(clipIds_[static_cast<std::size_t>(index)]); refreshInspector(); }
        };
        grid_.setTitle(juce::String::fromUTF8("노트 편집 격자"));
        for (const auto& [id, name] : std::vector<std::pair<int, juce::String>> { { 1, "1/4" }, { 2, "1/8" }, { 4, "1/16" }, { 8, "1/32" } }) grid_.addItem(name, id);
        grid_.setSelectedId(4, juce::dontSendNotification);
        grid_.onChange = [this] { updateGrid(); };
        for (auto* button : { &track_, &newClip_, &all_, &quantize_, &erase_, &add_, &apply_, &undo_, &redo_, &play_ }) addAndMakeVisible(button);
        track_.onClick = [this] { controller_.addMidiTrack(); refreshLists(true); };
        newClip_.onClick = [this] { createClip(); };
        all_.onClick = [this] { roll_.selectAll(); }; quantize_.onClick = [this] { roll_.quantizeSelected(); };
        erase_.onClick = [this] { roll_.deleteSelected(); };
        add_.onClick = [this] { submitNote(true); }; apply_.onClick = [this] { submitNote(false); };
        undo_.onClick = [this] { controller_.execute(project::Undo {}); timerCallback(); };
        redo_.onClick = [this] { controller_.execute(project::Redo {}); timerCallback(); };
        play_.onClick = [this] { controller_.playPause(); };
        const juce::String names[] { juce::String::fromUTF8("패턴 시작 박"), juce::String::fromUTF8("노트 길이 (박)"), juce::String::fromUTF8("음높이 0~127"), juce::String::fromUTF8("벨로시티 1~127") };
        for (int index = 0; index < 4; ++index) {
            addAndMakeVisible(fields_[index]); fields_[index].setTitle(names[index]); fields_[index].setInputRestrictions(24, index < 2 ? "0123456789." : "0123456789");
            fields_[index].onReturnKey = [this] { submitNote(false); };
            addAndMakeVisible(labels_[index]); labels_[index].setText(names[index], juce::dontSendNotification);
            labels_[index].setColour(juce::Label::textColourId, juce::Colour(0xff98a9ba));
        }
        fields_[0].setText("1"); fields_[1].setText("1"); fields_[2].setText("60"); fields_[3].setText("100");
        for (auto* label : { &shared_, &status_ }) { addAndMakeVisible(label); label->setColour(juce::Label::textColourId, juce::Colour(0xffa9b8c9)); }
        roll_.onSelection = [this] { refreshInspector(); };
        refreshLists(false); updateGrid(); timerCallback(); startTimerHz(10);
        viewport_.setViewPosition(0, (127 - 72) * PianoRoll::rowHeight);
    }
    ~PianoRollPanel() override { stopTimer(); roll_.onSelection = {}; viewport_.setViewedComponent(nullptr, false); }
    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(0xff1c232c)); g.setColour(juce::Colour(0xffe2eaf3));
        g.setFont(juce::FontOptions(22.0f)); g.drawText(juce::String::fromUTF8("피아노롤 · 노트 편집"), 24, 12, 420, 36, juce::Justification::centredLeft);
        g.setColour(juce::Colour(0xff98a9ba)); g.setFont(juce::FontOptions(12.0f));
        g.drawText(juce::String::fromUTF8("빈 곳 두 번 클릭: 생성 · 본문: 이동 · 오른쪽 끝: 길이 · Shift: 여러 노트 선택"), 24, 112, 900, 25, juce::Justification::centredLeft);
        roll_.paintRuler(g, { 0, 146, 1000, 28 }, viewport_.getViewPositionX());
    }
    void resized() override
    {
        undo_.setBounds(600, 16, 112, 30); redo_.setBounds(724, 16, 112, 30); play_.setBounds(848, 16, 128, 30);
        target_.setBounds(24, 64, 210, 30); track_.setBounds(246, 64, 96, 30); newClip_.setBounds(354, 64, 150, 30);
        clips_.setBounds(516, 64, 460, 30);
        viewport_.setBounds(0, 174, 1000, 324);
        const int xs[] { 24, 168, 312, 432 }, widths[] { 130, 130, 106, 106 };
        for (int index = 0; index < 4; ++index) { labels_[index].setBounds(xs[index], 508, widths[index], 22); fields_[index].setBounds(xs[index], 534, widths[index], 30); }
        add_.setBounds(558, 534, 126, 30); apply_.setBounds(696, 534, 126, 30);
        grid_.setBounds(24, 582, 130, 28); all_.setBounds(168, 582, 112, 28); quantize_.setBounds(294, 582, 142, 28); erase_.setBounds(450, 582, 112, 28);
        shared_.setBounds(578, 576, 398, 40); status_.setBounds(20, 620, 956, 24);
    }
private:
    void updateGrid()
    {
        const auto resolution = controller_.snapshot().project->ticksPerQuarter;
        for (int divisor : { 1, 2, 4, 8 }) grid_.setItemEnabled(divisor, resolution % divisor == 0);
        if (resolution % std::max(1, grid_.getSelectedId()) != 0) grid_.setSelectedId(1, juce::dontSendNotification);
        roll_.setGrid({ std::max(1, resolution / std::max(1, grid_.getSelectedId())) }); roll_.repaint();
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
        for (const auto& [id, clip] : source.project->midiClips) {
            clipIds_.push_back(id); clips_.addItem(juce::String(source.project->tracks.at(clip.trackId).name) + " @ "
                + juce::String(static_cast<double>(clip.position.value) / source.project->ticksPerQuarter + 1, 2), static_cast<int>(clipIds_.size()));
            if (id == roll_.clipId()) clips_.setSelectedId(static_cast<int>(clipIds_.size()), juce::dontSendNotification);
        }
        if (clips_.getSelectedId() == 0 && !clipIds_.empty()) { clips_.setSelectedId(1, juce::dontSendNotification); roll_.setClip(clipIds_.front()); }
        if (clipIds_.empty()) roll_.setClip({});
        generation_ = source.generation; revision_ = source.revision; updateGrid();
    }
    void createClip()
    {
        const auto index = target_.getSelectedItemIndex(); if (index < 0 || index >= static_cast<int>(trackIds_.size())) return;
        const auto source = controller_.snapshot(); const auto position = project::ticksAtSeconds(*source.project, controller_.positionSeconds());
        if (!position) return;
        const auto id = juce::Uuid().toString().toStdString();
        if (controller_.editMidi(project::CreateMidiClip { id, juce::Uuid().toString().toStdString(), trackIds_[static_cast<std::size_t>(index)], *position,
            { static_cast<std::int64_t>(source.project->ticksPerQuarter) * 16 } }, source)) { roll_.setClip(id); refreshLists(false); }
    }
    void refreshInspector()
    {
        const auto source = controller_.snapshot(); const auto clip = source.project->midiClips.find(roll_.clipId());
        if (clip == source.project->midiClips.end()) { shown_.reset(); shownId_.clear(); shared_.setText({}, juce::dontSendNotification); return; }
        const auto& pattern = source.project->patterns.at(clip->second.patternId);
        int references = 0;
        for (const auto& [id, item] : source.project->midiClips) { (void)id; if (item.patternId == clip->second.patternId) ++references; }
        shared_.setText(juce::String(static_cast<int>(pattern.notes.size())) + juce::String::fromUTF8(" 노트 · 같은 패턴을 쓰는 ") + juce::String(references)
            + juce::String::fromUTF8("개 클립에 함께 반영"), juce::dontSendNotification);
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
    void timerCallback() override
    {
        refreshLists(false); roll_.refresh(); refreshInspector();
        const bool available = !controller_.busy() && !controller_.inputActive();
        const bool hasClip = controller_.snapshot().project->midiClips.contains(roll_.clipId());
        for (auto* button : { &track_, &newClip_ }) button->setEnabled(available);
        for (auto* button : { &add_, &all_ }) button->setEnabled(available && hasClip);
        for (auto* button : { &quantize_, &erase_ }) button->setEnabled(available && !roll_.selectedNotes().empty());
        apply_.setEnabled(available && shown_.has_value());
        undo_.setEnabled(!controller_.inputActive() && controller_.canUndo()); redo_.setEnabled(!controller_.inputActive() && controller_.canRedo());
        roll_.setEnabled(!controller_.inputActive());
        play_.setButtonText(controller_.playing() ? juce::String::fromUTF8("정지") : juce::String::fromUTF8("재생"));
        if (observedStatus_ != controller_.status()) { observedStatus_ = controller_.status(); status_.setText(observedStatus_, juce::dontSendNotification); }
    }
    DesktopController& controller_;
    PianoRoll roll_;
    NoteViewport viewport_;
    juce::ComboBox target_, clips_, grid_;
    juce::TextEditor fields_[4]; juce::Label labels_[4], shared_, status_;
    juce::TextButton track_ { juce::String::fromUTF8("트랙 추가") }, newClip_ { juce::String::fromUTF8("현재 위치에 4마디") },
        all_ { juce::String::fromUTF8("전체 선택") }, quantize_ { juce::String::fromUTF8("선택 퀀타이즈") }, erase_ { juce::String::fromUTF8("선택 삭제") },
        add_ { juce::String::fromUTF8("노트 추가") }, apply_ { juce::String::fromUTF8("선택 노트 적용") },
        undo_ { juce::String::fromUTF8("실행 취소") }, redo_ { juce::String::fromUTF8("다시 실행") }, play_ { juce::String::fromUTF8("재생") };
    std::vector<project::Id> trackIds_, clipIds_;
    project::Id generation_, shownId_;
    project::Revision revision_ = std::numeric_limits<project::Revision>::max();
    std::optional<project::Note> shown_;
    juce::String observedStatus_;
};
class PianoRollWindow final : public juce::DialogWindow {
public:
    PianoRollWindow(DesktopController& controller, project::Id clip)
        : DialogWindow(juce::String::fromUTF8("피아노롤"), juce::Colour(0xff1c232c), true)
    {
        setUsingNativeTitleBar(true); setContentOwned(new PianoRollPanel(controller, std::move(clip)), true);
        centreWithSize(getWidth(), getHeight()); setVisible(true);
    }
    void closeButtonPressed() override { setVisible(false); }
};
}
std::unique_ptr<juce::DialogWindow> createPianoRollWindow(DesktopController& controller, project::Id clip) { return std::make_unique<PianoRollWindow>(controller, std::move(clip)); }
}
