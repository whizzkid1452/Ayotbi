#include "MixerPanel.h"

#include "TrackColour.h"
#include "WorkspaceColours.h"

#include <algorithm>
#include <map>

namespace ayotbi::desktop {
namespace {

constexpr int stripWidth = 146;
constexpr int stripSpacing = 6;
constexpr int minimumStripHeight = 232;

juce::String korean(const char* value) { return juce::String::fromUTF8(value); }

class MixerStrip final : public juce::Component {
public:
    MixerStrip(DesktopController& controller, project::Id track, TrackSelection selection)
        : controller_(controller), track_(std::move(track)), selection_(std::move(selection))
    {
        if (!track_.empty() && selection_.select) {
            addAndMakeVisible(heading_);
            heading_.onClick = [this] { selection_.select(track_); };
        }
        for (auto* slider : { &gain_, &pan_ }) addAndMakeVisible(slider);
        gain_.setRange(-60, 6, 0.01); gain_.setSliderStyle(juce::Slider::LinearVertical);
        gain_.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 78, 24); gain_.setTextValueSuffix(" dB"); gain_.setDoubleClickReturnValue(true, 0);
        gain_.setTitle(juce::String::fromUTF8("볼륨 데시벨"));
        mute_.setTooltip(juce::String::fromUTF8("이 트랙 음소거")); solo_.setTooltip(juce::String::fromUTF8("이 트랙만 듣기"));
        pan_.setRange(-1, 1, 0.001); pan_.setSliderStyle(juce::Slider::LinearHorizontal);
        pan_.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 104, 21); pan_.setDoubleClickReturnValue(true, 0);
        pan_.setTitle(juce::String::fromUTF8("팬 · 왼쪽 -1 · 오른쪽 1"));
        gain_.onDragStart = [this] { beginGesture(); }; pan_.onDragStart = [this] { beginGesture(); };
        gain_.onDragEnd = [this] { gesture_.reset(); sync(controller_.snapshot()); };
        pan_.onDragEnd = [this] { gesture_.reset(); sync(controller_.snapshot()); };
        gain_.onValueChange = [this] { submit(true); }; pan_.onValueChange = [this] { submit(false); };
        for (auto* button : { &mute_, &solo_ }) { addAndMakeVisible(button); button->setClickingTogglesState(true); }
        mute_.onClick = [this] { submitToggle(true); }; solo_.onClick = [this] { submitToggle(false); };
        if (track_.empty()) { pan_.setVisible(false); mute_.setVisible(false); solo_.setVisible(false); }
        sync(controller_.snapshot());
    }
    void sync(const project::ProjectSnapshot& source)
    {
        const auto found = source.project->tracks.find(track_);
        if (!track_.empty() && found == source.project->tracks.end()) { setEnabled(false); return; }
        name_ = track_.empty() ? juce::String::fromUTF8("마스터") : juce::String(found->second.name);
        const auto colour = track_.empty() ? workspaceColours::secondary : trackColourOf(*source.project, track_);
        if (colour != colour_) { colour_ = colour; repaint(); }
        heading_.setButtonText(name_);
        heading_.setToggleState(selection_.track() == track_, juce::dontSendNotification);
        const auto title = name_ + juce::String::fromUTF8(" 볼륨 데시벨"); gain_.setTitle(title);
        mute_.setTitle(name_ + juce::String::fromUTF8(" 음소거")); solo_.setTitle(name_ + juce::String::fromUTF8(" 솔로"));
        if (gesture_ && (source.generation != gesture_->source.generation || source.revision != gesture_->source.revision)) gesture_->cancelled = true;
        if (!gesture_ || gesture_->cancelled) {
            gain_.setValue(track_.empty() ? source.project->masterGainDb : found->second.gainDb, juce::dontSendNotification);
            if (!track_.empty()) pan_.setValue(found->second.pan, juce::dontSendNotification);
        }
        if (!track_.empty()) { mute_.setToggleState(found->second.muted, juce::dontSendNotification); solo_.setToggleState(found->second.solo, juce::dontSendNotification); }
        const bool available = !controller_.inputActive() && !controller_.busy();
        gain_.setEnabled(available); pan_.setEnabled(available); mute_.setEnabled(available); solo_.setEnabled(available);
        repaint();
    }
    void poll(double elapsed)
    {
        const auto levels = controller_.readLevels(track_);
        for (std::size_t index = 0; index < display_.size(); ++index) display_[index] = std::max(levels.decibels[index], display_[index] - static_cast<float>(24 * elapsed));
        overloaded_ = overloaded_ || levels.overloaded; repaint();
    }
    void resetPeak() { overloaded_ = false; }
    void paint(juce::Graphics& g) override
    {
        g.fillAll(track_.empty() ? workspaceColours::raised : workspaceColours::surface.brighter(0.04f));
        g.setColour(workspaceColours::separator); g.drawRect(getLocalBounds());
        g.setColour(colour_); g.fillRect(getLocalBounds().removeFromTop(3));
        g.setColour(track_.empty() ? workspaceColours::warningColour : workspaceColours::text); g.setFont(workspaceColours::strongFont(workspaceColours::labelSize));
        if (!heading_.isVisible()) g.drawFittedText(name_, heading_.getBounds(), juce::Justification::centred, 1);
        for (int channel = 0; channel < 2; ++channel) {
            const auto area = meterArea_.withX(meterArea_.getX() + channel * 15).withWidth(10).toFloat();
            g.setColour(workspaceColours::background); g.fillRect(area);
            const float amount = juce::jlimit(0.0f, 1.0f, (display_[static_cast<std::size_t>(channel)] + 60) / 66);
            g.setColour(display_[static_cast<std::size_t>(channel)] >= 0 ? workspaceColours::recordColour : workspaceColours::gitAdded);
            g.fillRect(area.withTrimmedTop(area.getHeight() * (1 - amount)));
        }
        g.setColour(overloaded_ ? workspaceColours::recordColour : workspaceColours::secondary); g.setFont(workspaceColours::captionFont());
        g.drawText(overloaded_ ? korean("0 dBFS 도달") : "L / R", meterTitleArea_, juce::Justification::centred);
        g.setColour(workspaceColours::secondary);
        g.setFont(workspaceColours::numericFont(workspaceColours::captionSize));
        const float peak = std::max(display_[0], display_[1]);
        g.drawText(peak <= -99 ? korean("무음") : juce::String(peak, 1) + " dBFS", meterValueArea_, juce::Justification::centred);
        g.setFont(workspaceColours::captionFont());
        if (!track_.empty()) g.drawText(korean("팬  L / R"), panTitleArea_, juce::Justification::centred);
    }
    void resized() override
    {
        auto area = getLocalBounds().reduced(8);
        heading_.setBounds(area.removeFromTop(26));
        area.removeFromTop(6);
        auto toggles = area.removeFromTop(24);
        mute_.setBounds(toggles.removeFromLeft(34));
        toggles.removeFromLeft(6);
        solo_.setBounds(toggles.removeFromLeft(34));
        meterTitleArea_ = toggles;

        pan_.setBounds(area.removeFromBottom(34));
        panTitleArea_ = area.removeFromBottom(15);
        area.removeFromTop(6);
        auto meterColumn = area.removeFromRight(52);
        meterValueArea_ = meterColumn.removeFromBottom(24);
        meterArea_ = meterColumn.withSizeKeepingCentre(25, meterColumn.getHeight());
        gain_.setBounds(area);
    }
private:
    struct Gesture { project::ProjectSnapshot source; project::Id group; bool cancelled = false; };
    void beginGesture() { gesture_ = Gesture { controller_.snapshot(), juce::Uuid().toString().toStdString(), false }; }
    void submit(bool gain)
    {
        if (gesture_ && gesture_->cancelled) return;
        const auto source = gesture_ ? gesture_->source : controller_.snapshot();
        const auto group = gesture_ ? std::optional(gesture_->group) : std::nullopt;
        bool accepted = false;
        if (track_.empty()) accepted = controller_.editMasterGain(gain_.getValue(), source, group);
        else {
            const auto found = source.project->tracks.find(track_); if (found == source.project->tracks.end()) return;
            const auto& track = found->second;
            MixerValues values { gain ? gain_.getValue() : track.gainDb, gain ? track.pan : pan_.getValue(), track.muted, track.solo };
            accepted = controller_.editMixer(track_, values, source, group);
        }
        if (gesture_) { if (accepted) gesture_->source = controller_.snapshot(); else gesture_->cancelled = true; }
        if (!accepted) sync(controller_.snapshot());
    }
    void submitToggle(bool mute)
    {
        const auto source = controller_.snapshot(); const auto found = source.project->tracks.find(track_); if (found == source.project->tracks.end()) return;
        const auto& track = found->second;
        controller_.editMixer(track_, { track.gainDb, track.pan, mute ? mute_.getToggleState() : track.muted, mute ? track.solo : solo_.getToggleState() }, source);
        sync(controller_.snapshot());
    }
    DesktopController& controller_;
    project::Id track_;
    juce::String name_;
    juce::Colour colour_;
    TrackSelection selection_;
    juce::TextButton heading_;
    juce::Slider gain_, pan_;
    juce::TextButton mute_ { "M" }, solo_ { "S" };
    std::optional<Gesture> gesture_;
    juce::Rectangle<int> meterTitleArea_, meterArea_, meterValueArea_, panTitleArea_;
    std::array<float, 2> display_ { -100, -100 };
    bool overloaded_ = false;
};

class MixerPanel final : public juce::Component, private juce::Timer, private juce::ListBoxModel {
public:
    MixerPanel(DesktopController& controller, TrackSelection selection, std::function<void()> openRouting)
        : controller_(controller), selection_(std::move(selection)), openRouting_(std::move(openRouting))
    {
        getProperties().set("detailFlexible", true);
        getProperties().set("detailMinimumHeight", 286);
        addAndMakeVisible(viewport_);
        viewport_.setViewedComponent(&strips_, false);
        viewport_.setScrollBarsShown(true, true);

        addAndMakeVisible(routes_);
        routes_.setTitle(korean("트랙별 출력과 센드"));
        routes_.setRowHeight(workspaceColours::controlHeight);
        routes_.setColour(juce::ListBox::backgroundColourId, workspaceColours::raised);
        routes_.setModel(this);

        addAndMakeVisible(routing_);
        routing_.onClick = [this] { requestRouting(); };
        routing_.setEnabled(static_cast<bool>(openRouting_));
        addAndMakeVisible(reset_);
        reset_.onClick = [this] { for (auto& strip : channels_) strip->resetPeak(); };
        reset_.setTooltip(korean("0 dBFS 도달 표시를 지웁니다. M: 음소거 · S: 솔로 · 슬라이더 더블클릭: 0으로 복원"));

        setSize(1000, 540);
        timerCallback();
        startTimerHz(30);
    }

    ~MixerPanel() override
    {
        stopTimer();
        routes_.setModel(nullptr);
        viewport_.setViewedComponent(nullptr, false);
    }

    void paint(juce::Graphics& g) override
    {
        using namespace workspaceColours;
        g.fillAll(surface);
        g.setColour(text);
        g.setFont(strongFont(labelSize));
        g.drawText(korean("채널 스트립"), stripHeading_, juce::Justification::centredLeft);
        g.drawText(korean("트랙 라우팅"), routeHeading_, juce::Justification::centredLeft);

        g.setColour(secondary);
        g.setFont(captionFont());
        if (routeRows_.empty())
            g.drawText(korean("라우팅할 트랙이 없습니다."), routes_.getBounds().reduced(8),
                juce::Justification::centredLeft);
        else {
            auto columns = routeColumns_.reduced(8, 0);
            g.drawText(korean("트랙"), columns.removeFromLeft(columns.getWidth() / 4), juce::Justification::centredLeft);
            g.drawText(korean("출력"), columns.removeFromLeft(columns.getWidth() / 3), juce::Justification::centredLeft);
            g.drawText(korean("센드 · 보조 출력"), columns, juce::Justification::centredLeft);
        }
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(12, 6);
        auto stripToolbar = area.removeFromTop(workspaceColours::controlHeight);
        reset_.setBounds(stripToolbar.removeFromRight(130));
        stripHeading_ = stripToolbar;
        area.removeFromTop(6);

        auto routingArea = area.removeFromBottom(126);
        auto routingToolbar = routingArea.removeFromTop(workspaceColours::controlHeight);
        routing_.setBounds(routingToolbar.removeFromRight(116));
        routeHeading_ = routingToolbar;
        routeColumns_ = routingArea.removeFromTop(22);
        routes_.setBounds(routingArea);
        area.removeFromBottom(8);
        viewport_.setBounds(area);
        layoutChannels();
    }

private:
    struct TrackRouteRow {
        juce::String name;
        juce::String output;
        juce::String sends;
    };

    void layoutChannels()
    {
        constexpr int pitch = stripWidth + stripSpacing;
        const int height = std::max(minimumStripHeight,
            viewport_.getHeight() - viewport_.getScrollBarThickness());
        strips_.setSize(std::max(viewport_.getMaximumVisibleWidth(), static_cast<int>(ids_.size()) * pitch), height);
        for (std::size_t index = 0; index < channels_.size(); ++index)
            channels_[index]->setBounds(static_cast<int>(index) * pitch, 0, stripWidth, height);
    }

    void refreshChannels(const project::ProjectSnapshot& source)
    {
        auto ids = source.project->trackOrder;
        ids.push_back({});
        if (ids == ids_ && source.generation == observed_.generation) return;

        channels_.clear();
        ids_ = std::move(ids);
        for (const auto& id : ids_) {
            auto strip = std::make_unique<MixerStrip>(controller_, id, selection_);
            strips_.addAndMakeVisible(*strip);
            channels_.push_back(std::move(strip));
        }
        layoutChannels();
    }

    void refreshRoutes(const project::ProjectSnapshot& source)
    {
        const auto& project = *source.project;
        routeRows_.clear();
        routeRows_.reserve(project.trackOrder.size());
        std::map<project::Id, std::size_t> rowByTrack;
        for (const auto& id : project.trackOrder) {
            rowByTrack.emplace(id, routeRows_.size());
            routeRows_.push_back({ juce::String(project.tracks.at(id).name), korean("연결 없음"), {} });
        }

        const auto destinationName = [&project](const project::Route& route) {
            if (!route.destinationTrackId) return korean("마스터");
            const auto destination = project.tracks.find(*route.destinationTrackId);
            return destination == project.tracks.end() ? korean("없는 트랙") : juce::String(destination->second.name);
        };
        for (const auto& [id, route] : project.routes) {
            const auto found = rowByTrack.find(route.sourceTrackId);
            if (found == rowByTrack.end()) continue;
            auto& row = routeRows_[found->second];
            auto destination = destinationName(route) + " " + juce::String(route.gainDb, 1) + " dB";
            if (route.instrumentOutput)
                destination = korean("악기 출력 ") + juce::String(route.instrumentOutput->busIndex + 1) + korean(" → ") + destination;

            if (route.kind == project::RouteKind::output) row.output = destination;
            else {
                if (route.kind == project::RouteKind::send)
                    destination += route.preFader ? korean(" · 볼륨 전") : korean(" · 볼륨 후");
                if (row.sends.isNotEmpty()) row.sends += "  /  ";
                row.sends += destination;
            }
        }
        observed_ = source;
        routes_.setVisible(!routeRows_.empty());
        routes_.updateContent();
        routes_.repaint();
        repaint(routeColumns_);
        repaint(routes_.getBounds());
    }

    void timerCallback() override
    {
        const auto source = controller_.snapshot();
        if (!observed_.project || source.generation != observed_.generation || source.revision != observed_.revision) {
            refreshChannels(source);
            refreshRoutes(source);
        }

        const auto selected = selection_.track();
        const auto& tracks = source.project->trackOrder;
        const auto found = std::find(tracks.begin(), tracks.end(), selected);
        const int row = found == tracks.end() ? -1 : static_cast<int>(found - tracks.begin());
        if (row != routes_.getSelectedRow()) {
            if (row < 0) routes_.deselectAllRows();
            else routes_.selectRow(row);
        }

        const auto now = juce::Time::getMillisecondCounterHiRes();
        const auto elapsed = juce::jlimit(0.0, 1.0, (now - lastPoll_) / 1000);
        lastPoll_ = now;
        for (auto& strip : channels_) {
            strip->sync(source);
            strip->poll(elapsed);
        }
    }

    void requestRouting()
    {
        if (!openRouting_) return;
        juce::MessageManager::callAsync([safe = juce::Component::SafePointer<MixerPanel>(this)] {
            if (safe) {
                // Opening another detail panel replaces this component.
                auto open = safe->openRouting_;
                open();
            }
        });
    }

    int getNumRows() override { return static_cast<int>(routeRows_.size()); }

    juce::String getNameForRow(int row) override
    {
        if (!juce::isPositiveAndBelow(row, getNumRows())) return {};
        const auto& route = routeRows_[static_cast<std::size_t>(row)];
        return route.name + korean(" · 출력 ") + route.output
            + korean(" · 센드와 보조 출력 ") + (route.sends.isEmpty() ? korean("없음") : route.sends);
    }

    void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override
    {
        if (!juce::isPositiveAndBelow(row, getNumRows())) return;
        using namespace workspaceColours;
        g.fillAll(selected ? raised.brighter(0.18f) : raised);
        const auto& route = routeRows_[static_cast<std::size_t>(row)];
        auto columns = juce::Rectangle<int> { width, height }.reduced(8, 0);
        g.setColour(text);
        g.setFont(captionFont());
        g.drawFittedText(route.name, columns.removeFromLeft(columns.getWidth() / 4).withTrimmedRight(6), juce::Justification::centredLeft, 1);
        g.drawFittedText(route.output, columns.removeFromLeft(columns.getWidth() / 3).withTrimmedRight(6), juce::Justification::centredLeft, 1);
        g.drawFittedText(route.sends.isEmpty() ? korean("없음") : route.sends, columns, juce::Justification::centredLeft, 1);
    }

    void selectedRowsChanged(int row) override
    {
        if (!selection_.select || !observed_.project || !juce::isPositiveAndBelow(row, getNumRows())) return;
        const auto& id = observed_.project->trackOrder[static_cast<std::size_t>(row)];
        if (selection_.track() != id) selection_.select(id);
    }

    void returnKeyPressed(int row) override
    {
        if (juce::isPositiveAndBelow(row, getNumRows())) requestRouting();
    }

    void listBoxItemDoubleClicked(int row, const juce::MouseEvent&) override
    {
        if (juce::isPositiveAndBelow(row, getNumRows())) requestRouting();
    }

    DesktopController& controller_;
    TrackSelection selection_;
    std::function<void()> openRouting_;
    juce::Viewport viewport_;
    juce::Component strips_;
    std::vector<std::unique_ptr<MixerStrip>> channels_;
    std::vector<project::Id> ids_;
    project::ProjectSnapshot observed_;
    std::vector<TrackRouteRow> routeRows_;
    juce::ListBox routes_;
    juce::Rectangle<int> stripHeading_, routeHeading_, routeColumns_;
    juce::TextButton routing_ { korean("라우팅 편집") };
    juce::TextButton reset_ { korean("피크 표시 지우기") };
    double lastPoll_ = juce::Time::getMillisecondCounterHiRes();
};

}

std::unique_ptr<juce::Component> createMixerPanel(DesktopController& controller, TrackSelection selection,
    std::function<void()> openRouting)
{
    return std::make_unique<MixerPanel>(controller, std::move(selection), std::move(openRouting));
}

}
