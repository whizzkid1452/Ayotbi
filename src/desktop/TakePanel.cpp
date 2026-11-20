#include "TakePanel.h"
#include "TakeLanes.h"
#include "WorkspaceColours.h"

#include "project/TakeEdit.h"

#include <charconv>

namespace ayotbi::desktop {
namespace {

juce::String tr(const char* value) { return juce::String::fromUTF8(value); }
juce::String tickText(project::Ticks tick) { return juce::String(static_cast<juce::int64>(tick.value)); }

class TakePanel final : public juce::Component, private juce::Timer {
public:
    TakePanel(DesktopController& controller, Timeline& timeline, const project::Id& group, const project::Id& take) : controller_(controller), timeline_(timeline), lanes_(controller)
    {
        getProperties().set("detailFlexible", true);
        getProperties().set("detailMinimumHeight", 446);
        setSize(670, 446);
        for (auto* component : std::initializer_list<juce::Component*> {
            &group_, &take_, &begin_, &end_, &beginLabel_, &endLabel_, &sections_, &status_, &laneViewport_, &linked_,
            &create_, &whole_, &replace_, &loop_, &dissolve_, &preview_ })
            addAndMakeVisible(*component);

        group_.setTitle(tr("테이크 그룹"));
        group_.setTextWhenNothingSelected(tr("테이크 그룹 선택"));
        take_.setTitle(tr("원본 테이크"));
        take_.setTextWhenNothingSelected(tr("원본 테이크 선택"));
        group_.onChange = [this] { refreshTakes({}); };
        take_.onChange = [this] {
            fillTakeRange();
            lanes_.selectTake(takeId());
        };
        laneViewport_.setViewedComponent(&lanes_, false);
        laneViewport_.setScrollBarsShown(true, false);
        laneViewport_.setScrollOnDragMode(juce::Viewport::ScrollOnDragMode::never);
        laneViewport_.setTitle(tr("테이크 레인 · 드래그하여 재생 구간 선택"));
        linked_.setTooltip(tr("함께 녹음한 트랙에 같은 패스와 시간을 적용합니다."));
        lanes_.onSelect = [this](const auto& id) {
            const auto found = std::ranges::find(takes_, id);
            if (found == takes_.end()) return;

            take_.setSelectedId(static_cast<int>(found - takes_.begin()) + 1, juce::dontSendNotification);
            lanes_.selectTake(id);
            fillTakeRange();
        };
        lanes_.onSwipe = [this](project::TakeSection section) {
            const auto id = section.takeId;
            apply(project::ReplaceCompRange { groupId(), std::move(section) }, groupId(), id);
        };
        beginLabel_.setText(tr("시작 (틱)"), juce::dontSendNotification);
        endLabel_.setText(tr("끝 (틱)"), juce::dontSendNotification);
        begin_.setTitle(tr("컴프 시작 (틱)"));
        end_.setTitle(tr("컴프 끝 (틱)"));
        for (auto* field : { &begin_, &end_ }) field->setInputRestrictions(19, "0123456789");
        sections_.setTitle(tr("현재 컴프 구간"));
        sections_.setMultiLine(true);
        sections_.setReadOnly(true);
        sections_.setScrollbarsShown(true);
        sections_.setTextToShowWhenEmpty(tr("선택한 그룹의 재생 구간이 표시됩니다."), workspaceColours::disabled);

        create_.onClick = [this] {
            const auto id = juce::Uuid().toString().toStdString();
            const auto primary = timeline_.selectedClip();
            apply(project::CreateTakeGroup { id, primary, timeline_.selectedClips() }, id, primary);
        };
        whole_.onClick = [this] { apply(project::UseWholeTake { groupId(), takeId() }, groupId(), takeId()); };
        replace_.onClick = [this] { replaceRange(); };
        preview_.onClick = [this] {
            if (controller_.previewing()) {
                controller_.stopPreview();
                return;
            }

            const auto current = controller_.snapshot();
            const auto group = current.project->takeGroups.find(groupId());
            if (group == current.project->takeGroups.end()) return;
            const auto take = group->second.audioTakes.find(takeId());
            if (take == group->second.audioTakes.end()) return;

            const auto& clip = take->second;
            controller_.previewAudio(controller_.audioFile(clip.assetHash), clip.assetHash, AudioPreviewRange { clip.sourceOffset, clip.sourceLength });
        };
        loop_.onClick = [this] {
            if (const auto loop = controller_.playbackLoop()) {
                begin_.setText(tickText(loop->begin), false);
                end_.setText(tickText(loop->end), false);
            }
        };
        dissolve_.onClick = [this] { apply(project::DissolveTakeGroup { groupId() }, {}, {}); };
        dissolve_.setTooltip(tr("원본 테이크를 개별 클립으로 되돌립니다."));
        refresh(group, take);
        timerCallback();
        startTimerHz(12);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(16, 10);
        auto groups = area.removeFromTop(30);
        create_.setBounds(groups.removeFromRight(std::min(158, groups.getWidth() / 3)));
        groups.removeFromRight(5);
        dissolve_.setBounds(groups.removeFromRight(84));
        group_.setBounds(groups.withTrimmedRight(5));
        area.removeFromTop(6);
        auto takes = area.removeFromTop(30);
        linked_.setBounds(takes.removeFromRight(std::min(106, takes.getWidth() / 4)));
        preview_.setBounds(takes.removeFromRight(std::min(126, takes.getWidth() / 3)).reduced(2, 0));
        whole_.setBounds(takes.removeFromRight(std::min(122, takes.getWidth() / 2)).reduced(2, 0));
        take_.setBounds(takes.withTrimmedRight(3));
        area.removeFromTop(8);
        laneViewport_.setBounds(area.removeFromTop(142));
        resizeLanes();

        auto labels = area.removeFromTop(22);
        auto fields = area.removeFromTop(28);
        const auto width = std::min(134, fields.getWidth() / 4);
        beginLabel_.setBounds(labels.removeFromLeft(width));
        endLabel_.setBounds(labels.removeFromLeft(width));
        begin_.setBounds(fields.removeFromLeft(width).withTrimmedRight(5));
        end_.setBounds(fields.removeFromLeft(width).withTrimmedRight(5));
        loop_.setBounds(fields.removeFromLeft(fields.getWidth() / 2).reduced(2, 0));
        replace_.setBounds(fields.reduced(2, 0));
        area.removeFromTop(8);
        status_.setBounds(area.removeFromBottom(30));
        sections_.setBounds(area);
    }

private:
    void resizeLanes()
    {
        const auto height = lanes_.contentHeight();
        const auto gutter = height > laneViewport_.getHeight() ? laneViewport_.getScrollBarThickness() : 0;
        lanes_.setSize(std::max(1, laneViewport_.getWidth() - gutter), height);
    }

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
        if (id.empty()) {
            lanes_.setGroup(source_, {}, {});
            resizeLanes();
            return;
        }

        const auto& project = *source_.project;
        const auto& group = project.takeGroups.at(id);
        if (!group.takeOrder.empty()) {
            takes_ = group.takeOrder;
        } else {
            for (const auto& entry : group.audioTakes) takes_.push_back(entry.first);
            for (const auto& entry : group.midiTakes) takes_.push_back(entry.first);
        }
        for (std::size_t i = 0; i < takes_.size(); ++i) {
            const auto range = project::takeRange(project, group, takes_[i]);
            auto label = tr("테이크 ") + juce::String(static_cast<int>(i + 1));
            if (range) label += tr(" · ") + tickText(range->begin) + " ~ " + tickText(range->end);
            take_.addItem(label, static_cast<int>(i + 1));
            if (takes_[i] == selected) take_.setSelectedId(static_cast<int>(i + 1), juce::dontSendNotification);
        }
        if (take_.getSelectedId() == 0) take_.setSelectedId(1, juce::dontSendNotification);
        fillTakeRange();
        lanes_.setGroup(source_, id, takes_);
        lanes_.selectTake(takeId());
        resizeLanes();
        if (project::linkedTakeGroups(project, id).size() < 2)
            linked_.setToggleState(false, juce::dontSendNotification);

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

        auto planned = linked_.getToggleState() ? project::planLinkedCompEdit(*source_.project, edit)
                                                : project::planTakeEdit(*source_.project, edit);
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
        lanes_.setEnabled(available);
        linked_.setEnabled(available && source_.project && project::linkedTakeGroups(*source_.project, groupId()).size() >= 2);
        const bool previewing = controller_.previewing();
        const auto group = source_.project->takeGroups.find(groupId());
        const bool audioTake = group != source_.project->takeGroups.end() && group->second.audioTakes.contains(takeId());
        preview_.setButtonText(previewing ? tr("듣기 정지") : tr("원본 구간 듣기"));
        preview_.setEnabled(available && (audioTake || previewing));
        replace_.setEnabled(hasTake);
        loop_.setEnabled(hasTake && controller_.playbackLoop().has_value());
    }

    DesktopController& controller_;
    Timeline& timeline_;
    project::ProjectSnapshot source_;
    std::vector<project::Id> groups_, takes_;
    TakeLanes lanes_;
    juce::Viewport laneViewport_;
    juce::ToggleButton linked_ { tr("연결 트랙") };
    juce::ComboBox group_, take_;
    juce::TextEditor begin_, end_, sections_;
    juce::Label beginLabel_, endLabel_, status_;
    juce::TextButton create_ { tr("선택 클립을 테이크로 묶기") }, whole_ { tr("전체 테이크 사용") },
        preview_ { tr("원본 구간 듣기") }, replace_ { tr("이 구간에 적용") }, loop_ { tr("루프 구간 입력") }, dissolve_ { tr("그룹 풀기") };
};

}

std::unique_ptr<juce::Component> createTakePanel(DesktopController& controller, Timeline& timeline, const project::Id& group, const project::Id& take)
{
    return std::make_unique<TakePanel>(controller, timeline, group, take);
}

}
