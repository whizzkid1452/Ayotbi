#include "MarkerPanel.h"

#include <algorithm>
#include <charconv>
#include <iterator>
#include <set>

namespace ayotbi::desktop {
namespace {

juce::String tr(const char* text) { return juce::String::fromUTF8(text); }

bool saveMarker(DesktopController& controller, const project::Id& id, const std::string& name,
    project::Ticks position, project::PutMode mode)
{
    return controller.execute(project::Apply { { project::Put<project::TimelineMarker> { id, { name, position }, mode } } });
}

class MarkerPanel final : public juce::Component, private juce::Timer {
public:
    explicit MarkerPanel(DesktopController& controller) : controller_(controller)
    {
        setSize(560, 224);
        for (auto* component : std::initializer_list<juce::Component*> {
            &markers_, &nameLabel_, &tickLabel_, &name_, &tick_, &add_, &apply_, &erase_, &go_, &previous_, &next_, &status_ })
            addAndMakeVisible(*component);

        markers_.setTitle(tr("타임라인 마커"));
        markers_.setTextWhenNothingSelected(tr("마커 선택"));
        markers_.onChange = [this] { showSelection(); };
        nameLabel_.setText(tr("마커 이름"), juce::dontSendNotification);
        tickLabel_.setText(tr("위치 (틱)"), juce::dontSendNotification);
        name_.setTitle(tr("마커 이름"));
        name_.setInputRestrictions(80);
        tick_.setTitle(tr("마커 위치 (틱)"));
        tick_.setInputRestrictions(19, "0123456789");
        name_.setText(tr("마커"), false);
        add_.onClick = [this] { submit(true); };
        apply_.onClick = [this] { submit(false); };
        erase_.onClick = [this] {
            const auto id = selected();
            if (id.empty() || !sameRevision()) return;

            if (controller_.execute(project::Apply { { project::Erase<project::TimelineMarker> { id } } })) refresh({});
            status_.setText(controller_.status(), juce::dontSendNotification);
        };
        go_.onClick = [this] { jump(selected()); };
        previous_.onClick = [this] { navigate(false); };
        next_.onClick = [this] { navigate(true); };
        timerCallback();
        startTimerHz(12);
    }

    void resized() override
    {
        markers_.setBounds(18, 16, 260, 30);
        go_.setBounds(290, 16, 64, 30);
        previous_.setBounds(365, 16, 82, 30);
        next_.setBounds(459, 16, 82, 30);

        nameLabel_.setBounds(18, 58, 340, 22);
        tickLabel_.setBounds(374, 58, 166, 22);
        name_.setBounds(18, 82, 340, 32);
        tick_.setBounds(374, 82, 166, 32);

        add_.setBounds(18, 130, 196, 32);
        apply_.setBounds(226, 130, 152, 32);
        erase_.setBounds(390, 130, 150, 32);
        status_.setBounds(18, 179, 522, 28);
    }

private:
    project::Id selected() const
    {
        const auto index = markers_.getSelectedItemIndex();
        return index >= 0 && static_cast<std::size_t>(index) < order_.size() ? order_[static_cast<std::size_t>(index)] : project::Id {};
    }

    void showSelection()
    {
        const auto id = selected();
        if (id.empty()) return;

        const auto& marker = source_.project->markers.at(id);
        name_.setText(juce::String(marker.name), false);
        tick_.setText(juce::String(static_cast<juce::int64>(marker.position.value)), false);
    }

    void refresh(const project::Id& selectedId)
    {
        source_ = controller_.snapshot();
        markers_.clear(juce::dontSendNotification);
        order_.clear();
        const auto& project = *source_.project;
        for (const auto& entry : project.markers) order_.push_back(entry.first);
        std::stable_sort(order_.begin(), order_.end(), [&](const auto& a, const auto& b) {
            return project.markers.at(a).position < project.markers.at(b).position;
        });
        for (const auto& id : order_) {
            const auto& marker = project.markers.at(id);
            markers_.addItem(juce::String(marker.name) + " · " + juce::String(project::secondsAtTicks(project, marker.position), 2) + " s",
                markers_.getNumItems() + 1);
            if (id == selectedId) markers_.setSelectedId(markers_.getNumItems(), juce::dontSendNotification);
        }
        showSelection();
    }

    bool sameRevision()
    {
        const auto now = controller_.snapshot();
        if (now.generation == source_.generation && now.revision == source_.revision) return true;

        status_.setText(tr("프로젝트가 바뀌었습니다. 마커를 다시 선택해주세요."), juce::dontSendNotification);
        return false;
    }

    void submit(bool create)
    {
        if (!sameRevision()) return;

        const auto name = name_.getText().trim().toStdString();
        const auto id = create ? juce::Uuid().toString().toStdString() : selected();
        if (name.empty() || name.size() > 240 || id.empty()) {
            status_.setText(tr("마커 이름을 입력해주세요."), juce::dontSendNotification);
            return;
        }

        project::Ticks position;
        if (create) {
            const auto at = project::ticksAtSeconds(*source_.project, controller_.positionSeconds());
            if (!at) return;

            position = controller_.snapArrangementPosition(*source_.project, *at);
        } else {
            const auto input = tick_.getText().toStdString();
            const auto parsed = std::from_chars(input.data(), input.data() + input.size(), position.value);
            if (parsed.ec != std::errc {} || parsed.ptr != input.data() + input.size()) {
                status_.setText(tr("위치를 0 이상의 정수 틱으로 입력해주세요."), juce::dontSendNotification);
                return;
            }
        }
        if (project::secondsAtTicks(*source_.project, position) > 86400) {
            status_.setText(tr("마커 위치는 24시간 이내여야 합니다."), juce::dontSendNotification);
            return;
        }

        const auto mode = create ? project::PutMode::create : project::PutMode::replace;
        if (saveMarker(controller_, id, name, position, mode))
            refresh(id);
        status_.setText(controller_.status(), juce::dontSendNotification);
    }

    void jump(const project::Id& id)
    {
        if (id.empty() || !sameRevision()) return;

        controller_.seek(project::secondsAtTicks(*source_.project, source_.project->markers.at(id).position));
        const auto index = std::find(order_.begin(), order_.end(), id) - order_.begin();
        markers_.setSelectedId(static_cast<int>(index) + 1, juce::sendNotificationSync);
    }

    void navigate(bool forward)
    {
        if (!sameRevision()) return;

        const auto& project = *source_.project;
        const auto now = project::ticksAtSeconds(project, controller_.positionSeconds());
        if (!now) return;

        const auto after = [&](const auto& id) { return project.markers.at(id).position > *now; };
        const auto before = [&](const auto& id) { return project.markers.at(id).position < *now; };
        if (forward) {
            const auto marker = std::find_if(order_.begin(), order_.end(), after);
            if (marker != order_.end()) jump(*marker);
        } else {
            const auto marker = std::find_if(order_.rbegin(), order_.rend(), before);
            if (marker != order_.rend()) jump(*marker);
        }
    }

    void timerCallback() override
    {
        const auto now = controller_.snapshot();
        if (now.generation != source_.generation) {
            refresh({});
        } else if (now.revision != source_.revision) {
            if (now.project->markers != source_.project->markers) refresh(selected());
            else source_ = now;
        }

        const bool available = !controller_.busy() && !controller_.inputActive() && !controller_.editingLocked();
        add_.setEnabled(available);
        const bool hasSelection = available && !selected().empty();
        for (auto* button : { &apply_, &erase_, &go_ }) button->setEnabled(hasSelection);
        for (auto* button : { &previous_, &next_ }) button->setEnabled(available && !order_.empty());
    }

    DesktopController& controller_;
    project::ProjectSnapshot source_;
    std::vector<project::Id> order_;
    juce::ComboBox markers_;
    juce::TextEditor name_, tick_;
    juce::Label nameLabel_, tickLabel_, status_;
    juce::TextButton add_ { tr("현재 위치에 마커 추가") }, apply_ { tr("선택 마커 수정") }, erase_ { tr("선택 마커 삭제") },
        go_ { tr("이동") }, previous_ { tr("이전 마커") }, next_ { tr("다음 마커") };
};

}

bool createMarkerAtPlayhead(DesktopController& controller, const project::Id& id, const std::string& name, bool snapToBar)
{
    const auto source = controller.snapshot();
    const auto ticks = project::ticksAtSeconds(*source.project, controller.positionSeconds());
    if (!ticks) return false;

    const auto bar = snapToBar ? project::barAt(*source.project, *ticks) : std::nullopt;
    const auto position = bar ? bar->start : *ticks;
    return saveMarker(controller, id, name, position, project::PutMode::create);
}

void goToAdjacentMarker(DesktopController& controller, bool forward)
{
    if (controller.inputActive() || controller.automationRecording()) return;

    const auto source = controller.snapshot();
    const auto current = project::ticksAtSeconds(*source.project, controller.positionSeconds());
    if (!current) return;

    std::set<project::Ticks> positions;
    for (const auto& [id, marker] : source.project->markers)
        positions.insert(marker.position);

    const auto after = forward ? positions.upper_bound(*current) : positions.lower_bound(*current);
    if ((forward && after == positions.end()) || (!forward && after == positions.begin())) return;

    const auto marker = forward ? after : std::prev(after);
    if (const auto end = std::next(marker); end != positions.end())
        controller.setPlaybackLoop(*marker, *end, controller.playbackLoop().value_or(PlaybackLoop {}).enabled);

    controller.seek(project::secondsAtTicks(*source.project, *marker));
}

std::unique_ptr<juce::Component> createMarkerPanel(DesktopController& controller)
{
    return std::make_unique<MarkerPanel>(controller);
}

}
