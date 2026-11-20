#include "MixerPanel.h"
#include "RoutingPanel.h"
#include "AutomationPanel.h"
#include "PluginLatencyPanel.h"
#include <cmath>
#include "WorkspaceColours.h"
#include "TrackColour.h"

namespace ayotbi::desktop {
namespace {
class MixerStrip final : public juce::Component {
public:
    MixerStrip(DesktopController& controller, project::Id track, TrackSelection selection)
        : controller_(controller), track_(std::move(track)), selection_(std::move(selection))
    {
        setSize(174, 480);
        if (!track_.empty() && selection_.select) {
            addAndMakeVisible(heading_);
            heading_.onClick = [this] { selection_.select(track_); };
        }
        for (auto* slider : { &gain_, &pan_ }) addAndMakeVisible(slider);
        gain_.setRange(-60, 6, 0.01); gain_.setSliderStyle(juce::Slider::LinearVertical);
        gain_.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 100, 26); gain_.setTextValueSuffix(" dB"); gain_.setDoubleClickReturnValue(true, 0);
        gain_.setTitle(juce::String::fromUTF8("볼륨 데시벨"));
        mute_.setTooltip(juce::String::fromUTF8("이 트랙 음소거")); solo_.setTooltip(juce::String::fromUTF8("이 트랙만 듣기"));
        pan_.setRange(-1, 1, 0.001); pan_.setSliderStyle(juce::Slider::LinearHorizontal);
        pan_.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 128, 24); pan_.setDoubleClickReturnValue(true, 0);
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
        if (!heading_.isVisible()) g.drawFittedText(name_, 12, 10, 150, 36, juce::Justification::centred, 2);
        for (int channel = 0; channel < 2; ++channel) {
            const int x = 126 + channel * 16;
            const juce::Rectangle<float> area { static_cast<float>(x), 100, 10, 254 };
            g.setColour(workspaceColours::background); g.fillRect(area);
            const float amount = juce::jlimit(0.0f, 1.0f, (display_[static_cast<std::size_t>(channel)] + 60) / 66);
            g.setColour(display_[static_cast<std::size_t>(channel)] >= 0 ? workspaceColours::recordColour : workspaceColours::gitAdded);
            g.fillRect(area.withTrimmedTop(area.getHeight() * (1 - amount)));
        }
        g.setColour(overloaded_ ? workspaceColours::recordColour : workspaceColours::secondary); g.setFont(workspaceColours::captionFont());
        g.drawText(overloaded_ ? juce::String::fromUTF8("0 dBFS 도달") : "L / R", 108, 70, 58, 24, juce::Justification::centred);
        g.setColour(workspaceColours::secondary);
        g.setFont(workspaceColours::numericFont(workspaceColours::captionSize));
        const float peak = std::max(display_[0], display_[1]);
        g.drawText(peak <= -99 ? juce::String::fromUTF8("무음") : juce::String(peak, 1) + " dBFS", 104, 364, 66, 24, juce::Justification::centred);
        g.setFont(workspaceColours::captionFont());
        if (!track_.empty()) g.drawText(juce::String::fromUTF8("팬  L / R"), 12, 402, 150, 20, juce::Justification::centred);
    }
    void resized() override
    {
        heading_.setBounds(10, 8, 154, 36);
        mute_.setBounds(12, 54, 46, 28); solo_.setBounds(64, 54, 46, 28);
        gain_.setBounds(14, 94, 96, 294); pan_.setBounds(12, 424, 150, 50);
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
    std::array<float, 2> display_ { -100, -100 };
    bool overloaded_ = false;
};

class MixerPanel final : public juce::Component, private juce::Timer {
public:
    explicit MixerPanel(DesktopController& controller, TrackSelection selection)
        : controller_(controller), selection_(std::move(selection))
    {
        setSize(1000, 540); addAndMakeVisible(viewport_); viewport_.setViewedComponent(&strips_, false); viewport_.setScrollBarsShown(true, true);
        getProperties().set("detailFlexible", true);
        getProperties().set("detailMinimumHeight", 200);
        for (auto* button : { &undo_, &redo_, &play_, &reset_, &routing_, &automation_, &plugins_ }) addAndMakeVisible(button);
        routing_.onClick = [this] { routingWindow_ = createRoutingWindow(controller_); };
        automation_.onClick = [this] { automationWindow_ = createAutomationWindow(controller_); };
        plugins_.onClick = [this] { pluginWindow_ = createPluginLatencyWindow(controller_); };
        undo_.onClick = [this] { controller_.execute(project::Undo {}); timerCallback(); };
        redo_.onClick = [this] { controller_.execute(project::Redo {}); timerCallback(); };
        play_.onClick = [this] { controller_.playPause(); }; reset_.onClick = [this] { for (auto& strip : channels_) strip->resetPeak(); };
        addAndMakeVisible(status_); status_.setColour(juce::Label::textColourId, workspaceColours::secondary);
        // Routing, automation and plugins are detail tabs; undo, playback and status live in the control bar and status bar.
        for (auto* duplicate : std::initializer_list<juce::Component*> { &routing_, &automation_, &plugins_, &undo_, &redo_, &play_, &status_ })
            duplicate->setVisible(false);
        reset_.setTooltip(juce::String::fromUTF8("0 dBFS 도달 표시를 지웁니다. M: 음소거 · S: 솔로 · 슬라이더 더블클릭: 0으로 복원"));
        refreshChannels(); timerCallback(); startTimerHz(30);
    }
    ~MixerPanel() override { stopTimer(); viewport_.setViewedComponent(nullptr, false); }
    void paint(juce::Graphics& g) override
    {
        g.fillAll(workspaceColours::surface);
    }
    void resized() override
    {
        auto area = getLocalBounds().reduced(12, 6);
        reset_.setBounds(area.removeFromTop(workspaceColours::controlHeight).removeFromRight(130));
        area.removeFromTop(6);
        viewport_.setBounds(area);
        strips_.setSize(std::max(viewport_.getMaximumVisibleWidth(), static_cast<int>(ids_.size()) * 182), 480);
    }
private:
    void refreshChannels()
    {
        const auto source = controller_.snapshot(); auto ids = source.project->trackOrder; ids.push_back({});
        if (ids == ids_ && source.generation == generation_) return;
        channels_.clear(); ids_ = std::move(ids); generation_ = source.generation;
        for (std::size_t index = 0; index < ids_.size(); ++index) {
            auto strip = std::make_unique<MixerStrip>(controller_, ids_[index], selection_);
            strips_.addAndMakeVisible(*strip);
            strip->setBounds(static_cast<int>(index) * 182, 0, 174, 480); channels_.push_back(std::move(strip));
        }
        strips_.setSize(std::max(viewport_.getMaximumVisibleWidth(), static_cast<int>(ids_.size()) * 182), 480);
    }
    void timerCallback() override
    {
        refreshChannels(); const auto source = controller_.snapshot();
        const auto now = juce::Time::getMillisecondCounterHiRes(); const auto elapsed = juce::jlimit(0.0, 1.0, (now - lastPoll_) / 1000); lastPoll_ = now;
        for (auto& strip : channels_) { strip->sync(source); strip->poll(elapsed); }
        undo_.setEnabled(!controller_.inputActive() && !controller_.automationRecording() && controller_.canUndo()); redo_.setEnabled(!controller_.inputActive() && !controller_.automationRecording() && controller_.canRedo());
        play_.setButtonText(controller_.playing() ? juce::String::fromUTF8("정지") : juce::String::fromUTF8("재생"));
        status_.setText(controller_.status(), juce::dontSendNotification);
    }
    DesktopController& controller_;
    TrackSelection selection_;
    juce::Viewport viewport_;
    juce::Component strips_;
    std::vector<std::unique_ptr<MixerStrip>> channels_;
    std::vector<project::Id> ids_;
    project::Id generation_;
    std::unique_ptr<juce::DialogWindow> routingWindow_;
    std::unique_ptr<juce::DialogWindow> automationWindow_;
    std::unique_ptr<juce::DialogWindow> pluginWindow_;
    juce::TextButton routing_ { juce::String::fromUTF8("버스·라우팅") };
    juce::TextButton automation_ { juce::String::fromUTF8("오토메이션") };
    juce::TextButton plugins_ { juce::String::fromUTF8("플러그인·지연") };
    juce::TextButton reset_ { juce::String::fromUTF8("피크 표시 지우기") }, undo_ { juce::String::fromUTF8("실행 취소") },
        redo_ { juce::String::fromUTF8("다시 실행") }, play_ { juce::String::fromUTF8("재생") };
    juce::Label status_;
    double lastPoll_ = juce::Time::getMillisecondCounterHiRes();
};

}

std::unique_ptr<juce::Component> createMixerPanel(DesktopController& controller, TrackSelection selection)
{
    return std::make_unique<MixerPanel>(controller, std::move(selection));
}

}
