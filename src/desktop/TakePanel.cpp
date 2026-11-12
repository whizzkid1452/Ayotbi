#include "TakePanel.h"

#include "project/TakeEdit.h"

#include <charconv>

namespace ayotbi::desktop {
namespace {

juce::String tr(const char* value) { return juce::String::fromUTF8(value); }
juce::String tickText(project::Ticks tick) { return juce::String(static_cast<juce::int64>(tick.value)); }

class TakePanel final : public juce::Component, private juce::Timer {
public:
    TakePanel(DesktopController& controller, Timeline& timeline) : controller_(controller), timeline_(timeline)
    {
        setSize(670, 340);
        for (auto* component : std::initializer_list<juce::Component*> {
            &group_, &take_, &begin_, &end_, &beginLabel_, &endLabel_, &sections_, &status_,
            &create_, &whole_, &replace_, &loop_, &dissolve_ })
            addAndMakeVisible(*component);

        group_.setTitle(tr("테이크 그룹"));
        group_.setTextWhenNothingSelected(tr("테이크 그룹 선택"));
        take_.setTitle(tr("원본 테이크"));
        take_.setTextWhenNothingSelected(tr("원본 테이크 선택"));
        group_.onChange = [this] { refreshTakes({}); };
        take_.onChange = [this] { fillTakeRange(); };
        beginLabel_.setText(tr("시작 (틱)"), juce::dontSendNotification);
        endLabel_.setText(tr("끝 (틱)"), juce::dontSendNotification);
        begin_.setTitle(tr("컴프 시작 (틱)"));
        end_.setTitle(tr("컴프 끝 (틱)"));
        for (auto* field : { &begin_, &end_ }) field->setInputRestrictions(19, "0123456789");
        sections_.setTitle(tr("현재 컴프 구간"));
        sections_.setMultiLine(true);
        sections_.setReadOnly(true);
        sections_.setScrollbarsShown(true);
        sections_.setTextToShowWhenEmpty(tr("선택한 그룹의 재생 구간이 표시됩니다."), juce::Colours::grey);

        create_.onClick = [this] {
            const auto id = juce::Uuid().toString().toStdString();
            const auto primary = timeline_.selectedClip();
            apply(project::CreateTakeGroup { id, primary, timeline_.selectedClips() }, id, primary);
        };
        whole_.onClick = [this] { apply(project::UseWholeTake { groupId(), takeId() }, groupId(), takeId()); };
        replace_.onClick = [this] { replaceRange(); };
        loop_.onClick = [this] {
            if (const auto loop = controller_.playbackLoop()) {
                begin_.setText(tickText(loop->begin), false);
                end_.setText(tickText(loop->end), false);
            }
        };
        dissolve_.onClick = [this] { apply(project::DissolveTakeGroup { groupId() }, {}, {}); };
        dissolve_.setTooltip(tr("원본 테이크를 개별 클립으로 되돌립니다."));
        timerCallback();
        startTimerHz(12);
    }

    void resized() override
    {
        create_.setBounds(16, 16, 191, 30);
        group_.setBounds(217, 16, 285, 30);
        dissolve_.setBounds(512, 16, 142, 30);
        take_.setBounds(16, 60, 445, 30);
        whole_.setBounds(474, 60, 180, 30);
        beginLabel_.setBounds(16, 102, 115, 22);
        endLabel_.setBounds(151, 102, 115, 22);
        begin_.setBounds(16, 126, 125, 30);
        end_.setBounds(151, 126, 125, 30);
        loop_.setBounds(294, 126, 167, 30);
        replace_.setBounds(474, 126, 180, 30);
        sections_.setBounds(16, 172, 638, 113);
        status_.setBounds(16, 296, 638, 28);
    }

private:
    static project::Id selectedId(const juce::ComboBox& box, const std::vector<project::Id>& ids)
    {
        const auto index = box.getSelectedItemIndex();
        return index >= 0 && static_cast<std::size_t>(index) < ids.size() ? ids[static_cast<std::size_t>(index)] : project::Id {};
    }

    project::Id groupId() const { return selectedId(group_, groups_); }
    project::Id takeId() const { return selectedId(take_, takes_); }

    void fillTakeRange()
    {
        if (groupId().empty() || takeId().empty()) return;

        const auto& project = *source_.project;
        if (const auto range = project::takeRange(project, project.takeGroups.at(groupId()), takeId())) {
            begin_.setText(tickText(range->begin), false);
            end_.setText(tickText(range->end), false);
        }
    }

    void refreshTakes(const project::Id& selected)
    {
        takes_.clear();
        take_.clear(juce::dontSendNotification);
        sections_.clear();
        const auto id = groupId();
        if (id.empty()) return;

        const auto& project = *source_.project;
        const auto& group = project.takeGroups.at(id);
        for (const auto& entry : group.audioTakes) takes_.push_back(entry.first);
        for (const auto& entry : group.midiTakes) takes_.push_back(entry.first);
        for (std::size_t i = 0; i < takes_.size(); ++i) {
            const auto range = project::takeRange(project, group, takes_[i]);
            auto label = tr("테이크 ") + juce::String(static_cast<int>(i + 1));
            if (range) label += tr(" · ") + tickText(range->begin) + " ~ " + tickText(range->end);
            take_.addItem(label, static_cast<int>(i + 1));
            if (takes_[i] == selected) take_.setSelectedId(static_cast<int>(i + 1), juce::dontSendNotification);
        }
        if (take_.getSelectedId() == 0) take_.setSelectedId(1, juce::dontSendNotification);
        fillTakeRange();

        juce::StringArray lines;
        for (const auto& section : group.sections) {
            const auto number = std::find(takes_.begin(), takes_.end(), section.takeId) - takes_.begin() + 1;
            const auto span = section.wholeTake ? tr("전체") : tickText(section.begin) + " ~ " + tickText(section.end);
            lines.add(tr("테이크 ") + juce::String(static_cast<int>(number)) + " · " + span);
        }
        sections_.setText(lines.joinIntoString("\n"), false);
    }

    void refresh(const project::Id& selectedGroup, const project::Id& selectedTake)
    {
        source_ = controller_.snapshot();
        groups_.clear();
        group_.clear(juce::dontSendNotification);
        const auto& project = *source_.project;
        for (const auto& [id, group] : project.takeGroups) {
            groups_.push_back(id);
            const auto name = juce::String(project.tracks.at(group.trackId).name);
            const auto location = group.sections.empty() ? tr("재생 구간 없음")
                : juce::String(project::secondsAtTicks(project, group.sections.front().begin), 2) + " s";
            group_.addItem(name + tr(" · ") + location, static_cast<int>(groups_.size()));
            if (id == selectedGroup) group_.setSelectedId(static_cast<int>(groups_.size()), juce::dontSendNotification);
        }
        if (group_.getSelectedId() == 0 && !groups_.empty()) group_.setSelectedId(1, juce::dontSendNotification);
        refreshTakes(selectedTake);
    }

    void replaceRange()
    {
        project::TakeSection section { takeId(), {}, {} };
        const auto read = [](const juce::TextEditor& field, project::Ticks& tick) {
            const auto input = field.getText().toStdString();
            const auto parsed = std::from_chars(input.data(), input.data() + input.size(), tick.value);
            return parsed.ec == std::errc {} && parsed.ptr == input.data() + input.size();
        };
        if (!read(begin_, section.begin) || !read(end_, section.end)) {
            status_.setText(tr("시작과 끝을 정수 틱으로 입력해주세요."), juce::dontSendNotification);
            return;
        }

        apply(project::ReplaceCompRange { groupId(), section }, groupId(), takeId());
    }

    void apply(project::TakeEdit edit, const project::Id& selectedGroup, const project::Id& selectedTake)
    {
        const auto current = controller_.snapshot();
        if (source_.generation != current.generation || source_.revision != current.revision) {
            status_.setText(tr("프로젝트가 바뀌었습니다. 테이크를 다시 선택해주세요."), juce::dontSendNotification);
            return;
        }

        auto planned = project::planTakeEdit(*source_.project, edit);
        if (const auto* issues = std::get_if<project::ValidationIssues>(&planned)) {
            status_.setText(juce::String(issues->front().message), juce::dontSendNotification);
            return;
        }

        if (controller_.execute(std::get<project::Apply>(std::move(planned)))) refresh(selectedGroup, selectedTake);
        status_.setText(controller_.status(), juce::dontSendNotification);
    }

    void timerCallback() override
    {
        const auto now = controller_.snapshot();
        if (now.generation != source_.generation) refresh({}, {});
        else if (now.revision != source_.revision) refresh(groupId(), takeId());

        const bool available = !controller_.busy() && !controller_.inputActive() && !controller_.editingLocked();
        create_.setEnabled(available && timeline_.selectedClips().size() >= 2);
        dissolve_.setEnabled(available && !groupId().empty());
        const bool hasTake = available && !takeId().empty();
        whole_.setEnabled(hasTake);
        replace_.setEnabled(hasTake);
        loop_.setEnabled(hasTake && controller_.playbackLoop().has_value());
    }

    DesktopController& controller_;
    Timeline& timeline_;
    project::ProjectSnapshot source_;
    std::vector<project::Id> groups_, takes_;
    juce::ComboBox group_, take_;
    juce::TextEditor begin_, end_, sections_;
    juce::Label beginLabel_, endLabel_, status_;
    juce::TextButton create_ { tr("선택 클립을 테이크로 묶기") }, whole_ { tr("전체 테이크 사용") },
        replace_ { tr("이 구간에 적용") }, loop_ { tr("루프 구간 입력") }, dissolve_ { tr("그룹 풀기") };
};

class TakeWindow final : public juce::DialogWindow {
public:
    TakeWindow(DesktopController& controller, Timeline& timeline)
        : DialogWindow(tr("테이크 컴핑"), juce::Colour(0xff1c232c), true)
    {
        setUsingNativeTitleBar(true);
        setContentOwned(new TakePanel(controller, timeline), true);
        centreWithSize(getWidth(), getHeight());
        setVisible(true);
    }

    void closeButtonPressed() override { setVisible(false); }
};

}

std::unique_ptr<juce::DialogWindow> createTakeWindow(DesktopController& controller, Timeline& timeline)
{
    return std::make_unique<TakeWindow>(controller, timeline);
}

}
