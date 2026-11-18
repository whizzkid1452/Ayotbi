#include "RoutingPanel.h"
#include <cmath>
#include "WorkspaceColours.h"

namespace ayotbi::desktop {
namespace {
juce::String korean(const char* text) { return juce::String::fromUTF8(text); }
std::optional<double> parseGain(const std::string& input)
{
    try {
        std::size_t consumed = 0; const double value = std::stod(input, &consumed);
        if (consumed == input.size() && std::isfinite(value)) return value;
    } catch (const std::invalid_argument&) { return {}; }
    catch (const std::out_of_range&) { return {}; }
    return {};
}
class RoutingPanel final : public juce::Component, private juce::Timer {
public:
    explicit RoutingPanel(DesktopController& controller, TrackSelection selection = {})
        : controller_(controller), selection_(std::move(selection))
    {
        setSize(1000, 650);
        for (auto* combo : { &tracks_, &routes_, &destination_ }) addAndMakeVisible(combo);
        tracks_.setTitle(korean("원본 트랙")); routes_.setTitle(korean("편집할 연결")); destination_.setTitle(korean("목적지"));
        for (auto* field : { &busName_, &gain_ }) addAndMakeVisible(field);
        busName_.setTitle(korean("새 버스 이름")); busName_.setTextToShowWhenEmpty(korean("버스 이름"), workspaceColours::secondary);
        gain_.setTitle(korean("연결 게인 데시벨")); gain_.setInputRestrictions(12, "0123456789.-");
        gain_.onTextChange = [this] { validationError_.clear(); };
        for (auto* button : { &addBus_, &removeTrack_, &addSend_, &apply_, &removeSend_, &undo_, &redo_ }) addAndMakeVisible(button);
        addAndMakeVisible(preFader_); preFader_.setButtonText(korean("트랙 볼륨 전 센드"));
        addAndMakeVisible(graph_); graph_.setMultiLine(true); graph_.setReadOnly(true); graph_.setScrollbarsShown(true); graph_.setTitle(korean("전체 신호 경로"));
        addAndMakeVisible(status_); status_.setColour(juce::Label::textColourId, workspaceColours::secondary);
        tracks_.onChange = [this] {
            if (selection_.select && !selectedTrack().empty()) selection_.select(selectedTrack());
            selectTrack();
        };
        routes_.onChange = [this] { selectRoute(); };
        addBus_.onClick = [this] {
            controller_.editRouting(project::CreateBus { newId(), newId(), busName_.getText().trim().toStdString() }, controller_.snapshot()); refresh();
        };
        apply_.onClick = [this] { submit(false); }; addSend_.onClick = [this] { submit(true); };
        removeSend_.onClick = [this] {
            const auto id = selectedRoute(); if (id.empty()) return;
            controller_.editRouting(project::RemoveSend { id }, observed_); refresh();
        };
        removeTrack_.onClick = [this] { confirmDelete(); };
        undo_.onClick = [this] { controller_.execute(project::Undo {}); refresh(); };
        redo_.onClick = [this] { controller_.execute(project::Redo {}); refresh(); };
        refresh(); startTimerHz(5);
    }
    ~RoutingPanel() override { stopTimer(); }
    void paint(juce::Graphics& g) override
    {
        g.fillAll(workspaceColours::surface); g.setColour(workspaceColours::text); g.setFont(juce::FontOptions(22.0f));
        g.drawText(korean("버스·센드·라우팅"), 24, 12, 440, 38, juce::Justification::centredLeft);
        g.setFont(juce::FontOptions(13.0f)); g.setColour(workspaceColours::secondary);
        g.drawText(korean("출력은 하나 · 센드는 여러 개 · 순환 연결은 거절 · 편집 한 번은 실행 취소 한 번"), 24, 54, 930, 26, juce::Justification::centredLeft);
        g.drawText(korean("원본 트랙"), 24, 132, 250, 22, juce::Justification::centredLeft);
        g.drawText(korean("편집할 연결"), 24, 204, 280, 22, juce::Justification::centredLeft);
        g.drawText(korean("목적지"), 336, 204, 256, 22, juce::Justification::centredLeft);
        g.drawText(korean("연결 게인 · dB"), 620, 204, 150, 22, juce::Justification::centredLeft);
        g.drawText(korean("전체 신호 경로 · 트랙 볼륨과 출력 게인은 별도로 적용"), 24, 332, 900, 24, juce::Justification::centredLeft);
    }
    void resized() override
    {
        busName_.setBounds(24, 90, 270, 30); addBus_.setBounds(306, 90, 126, 30); removeTrack_.setBounds(448, 90, 180, 30);
        undo_.setBounds(720, 20, 118, 30); redo_.setBounds(850, 20, 126, 30);
        tracks_.setBounds(24, 158, 604, 30); routes_.setBounds(24, 232, 284, 30); destination_.setBounds(336, 232, 256, 30);
        gain_.setBounds(620, 232, 130, 30); preFader_.setBounds(774, 232, 202, 30);
        apply_.setBounds(24, 282, 180, 30); addSend_.setBounds(218, 282, 180, 30); removeSend_.setBounds(412, 282, 180, 30);
        graph_.setBounds(24, 362, 952, 232); status_.setBounds(20, 610, 956, 28);
    }
private:
    static project::Id newId() { return juce::Uuid().toString().toStdString(); }
    project::Id selectedTrack() const { const int index = tracks_.getSelectedId() - 1; return index >= 0 && index < static_cast<int>(trackIds_.size()) ? trackIds_[static_cast<std::size_t>(index)] : project::Id {}; }
    project::Id selectedRoute() const { const int index = routes_.getSelectedId() - 1; return index >= 0 && index < static_cast<int>(routeIds_.size()) ? routeIds_[static_cast<std::size_t>(index)] : project::Id {}; }
    juce::String trackName(const std::optional<project::Id>& id) const
    {
        if (!id) return korean("마스터");
        const auto found = observed_.project->tracks.find(*id); return found == observed_.project->tracks.end() ? korean("없는 트랙") : juce::String(found->second.name);
    }
    void refresh()
    {
        const auto shared = selection_.track();
        const auto selected = shared != lastTrackSelection_ && !shared.empty() ? shared : selectedTrack();
        lastTrackSelection_ = shared;
        observed_ = controller_.snapshot();
        trackIds_ = observed_.project->trackOrder;
        tracks_.clear(juce::dontSendNotification);
        for (std::size_t index = 0; index < trackIds_.size(); ++index) {
            const auto& track = observed_.project->tracks.at(trackIds_[index]);
            tracks_.addItem(juce::String(track.name) + (track.kind == project::TrackKind::bus ? korean(" · 버스") : ""), static_cast<int>(index) + 1);
        }
        const auto found = std::find(trackIds_.begin(), trackIds_.end(), selected);
        tracks_.setSelectedId(found == trackIds_.end() ? (trackIds_.empty() ? 0 : 1) : static_cast<int>(found - trackIds_.begin()) + 1, juce::dontSendNotification);
        selectTrack(); juce::String text;
        for (const auto& track : trackIds_) for (const auto& [id, route] : observed_.project->routes) {
            (void)id; if (route.sourceTrackId != track) continue;
            juce::String label;
            if (route.instrumentOutput) label = korean("  →  악기 출력 ") + juce::String(route.instrumentOutput->busIndex + 1) + korean("  →  ");
            else if (route.kind == project::RouteKind::output) label = korean("  →  출력  →  ");
            else label = route.preFader ? korean("  →  볼륨 전 센드  →  ") : korean("  →  볼륨 후 센드  →  ");

            text << trackName(track) << label << trackName(route.destinationTrackId) << "    " << juce::String(route.gainDb, 2) << " dB\n";
        }
        graph_.setText(text, false); updateAvailability();
    }
    void selectTrack()
    {
        const auto previousRoute = selectedRoute();
        routes_.clear(juce::dontSendNotification); destination_.clear(juce::dontSendNotification); routeIds_.clear(); destinations_.clear();
        destination_.addItem(korean("마스터"), 1); destinations_.push_back(std::nullopt);
        for (const auto& id : trackIds_) if (id != selectedTrack() && observed_.project->tracks.at(id).kind == project::TrackKind::bus) {
            destinations_.push_back(id); destination_.addItem(trackName(id), static_cast<int>(destinations_.size()));
        }
        for (const auto& [id, route] : observed_.project->routes) if (route.sourceTrackId == selectedTrack() && !route.instrumentOutput) {
            routeIds_.push_back(id); routes_.addItem((route.kind == project::RouteKind::output ? korean("출력 → ") : korean("센드 → ")) + trackName(route.destinationTrackId), static_cast<int>(routeIds_.size()));
        }
        auto selected = std::find(routeIds_.begin(), routeIds_.end(), previousRoute);
        if (selected == routeIds_.end()) selected = std::find_if(routeIds_.begin(), routeIds_.end(), [this](const auto& id) {
            return observed_.project->routes.at(id).kind == project::RouteKind::output;
        });
        routes_.setSelectedId(selected == routeIds_.end() ? 0 : static_cast<int>(selected - routeIds_.begin()) + 1, juce::dontSendNotification); selectRoute();
    }
    void selectRoute()
    {
        const auto found = observed_.project->routes.find(selectedRoute());
        if (found == observed_.project->routes.end()) { destination_.setSelectedId(1, juce::dontSendNotification); gain_.setText("0", false); preFader_.setToggleState(false, juce::dontSendNotification); return; }
        const auto& route = found->second; const auto target = std::find(destinations_.begin(), destinations_.end(), route.destinationTrackId);
        destination_.setSelectedId(target == destinations_.end() ? 1 : static_cast<int>(target - destinations_.begin()) + 1, juce::dontSendNotification);
        gain_.setText(juce::String(route.gainDb, 2), false); preFader_.setToggleState(route.preFader, juce::dontSendNotification); updateAvailability();
    }
    void submit(bool create)
    {
        const auto input = gain_.getText().trim().toStdString(); const int index = destination_.getSelectedId() - 1;
        const auto value = parseGain(input);
        if (!value) {
            validationError_ = korean("연결 게인을 숫자로 입력해주세요."); updateAvailability(); return;
        }
        validationError_.clear();
        if (index < 0 || index >= static_cast<int>(destinations_.size()) || selectedTrack().empty()) return;
        project::Route route;
        if (!create) { const auto found = observed_.project->routes.find(selectedRoute()); if (found == observed_.project->routes.end()) return; route = found->second; }
        else { route.sourceTrackId = selectedTrack(); route.kind = project::RouteKind::send; }
        route.destinationTrackId = destinations_[static_cast<std::size_t>(index)]; route.gainDb = *value; route.preFader = route.kind == project::RouteKind::send && preFader_.getToggleState();
        controller_.editRouting(project::SetRoute { create ? newId() : selectedRoute(), route, create ? project::PutMode::create : project::PutMode::replace }, observed_); refresh();
    }
    void confirmDelete()
    {
        const auto id = selectedTrack(); if (id.empty()) return; const auto expected = observed_;
        juce::AlertWindow::showAsync(juce::MessageBoxOptions {}.withTitle(korean("트랙 삭제"))
            .withMessage(trackName(id) + korean(" 트랙과 소유 클립·악기·연결을 삭제합니다. 이 버스로 들어오는 출력은 마스터로 돌아갑니다. 실행 취소로 복원할 수 있습니다."))
            .withButton(korean("삭제" )).withButton(korean("취소")),
            [safe = juce::Component::SafePointer<RoutingPanel>(this), id, expected](int result) {
                if (result != 1 || !safe) return; safe->controller_.editRouting(project::RemoveTrack { id }, expected); safe->refresh();
            });
    }
    void updateAvailability()
    {
        const bool enabled = !controller_.busy() && !controller_.inputActive(); const auto route = observed_.project->routes.find(selectedRoute());
        addBus_.setEnabled(enabled); removeTrack_.setEnabled(enabled && !selectedTrack().empty()); addSend_.setEnabled(enabled && !selectedTrack().empty());
        apply_.setEnabled(enabled && route != observed_.project->routes.end()); removeSend_.setEnabled(enabled && route != observed_.project->routes.end() && route->second.kind == project::RouteKind::send);
        undo_.setEnabled(enabled && controller_.canUndo()); redo_.setEnabled(enabled && controller_.canRedo());
        status_.setText(validationError_.isEmpty() ? controller_.status() : validationError_, juce::dontSendNotification);
    }
    void timerCallback() override
    {
        const auto current = controller_.snapshot();
        if (current.generation != observed_.generation || current.revision != observed_.revision
            || selection_.track() != lastTrackSelection_) refresh();
        else updateAvailability();
    }
    DesktopController& controller_;
    TrackSelection selection_;
    project::Id lastTrackSelection_;

    project::ProjectSnapshot observed_;
    std::vector<project::Id> trackIds_, routeIds_;
    std::vector<std::optional<project::Id>> destinations_;
    juce::ComboBox tracks_, routes_, destination_;
    juce::TextEditor busName_, gain_, graph_;
    juce::ToggleButton preFader_;
    juce::TextButton addBus_ { korean("버스 추가") }, removeTrack_ { korean("선택 트랙 삭제") },
        addSend_ { korean("새 센드 추가") }, apply_ { korean("연결 변경 적용") }, removeSend_ { korean("선택 센드 삭제") },
        undo_ { korean("실행 취소") }, redo_ { korean("다시 실행") };
    juce::Label status_;
    juce::String validationError_;
};
class RoutingWindow final : public juce::DialogWindow {
public:
    explicit RoutingWindow(DesktopController& controller) : DialogWindow(korean("라우팅"), workspaceColours::surface, true)
    {
        setUsingNativeTitleBar(true); setContentOwned(new RoutingPanel(controller), true); centreWithSize(getWidth(), getHeight()); setVisible(true);
    }
    void closeButtonPressed() override { setVisible(false); }
};
}
std::unique_ptr<juce::Component> createRoutingPanel(DesktopController& controller, TrackSelection selection)
{
    return std::make_unique<RoutingPanel>(controller, std::move(selection));
}

std::unique_ptr<juce::DialogWindow> createRoutingWindow(DesktopController& controller) { return std::make_unique<RoutingWindow>(controller); }
}
