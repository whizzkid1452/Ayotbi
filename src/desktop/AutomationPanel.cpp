#include "AutomationPanel.h"
#include "AutomationCurveView.h"
#include <cmath>
#include <limits>
#include "WorkspaceColours.h"

namespace ayotbi::desktop {
namespace {
juce::String text(const char* value) { return juce::String::fromUTF8(value); }
std::optional<double> number(const juce::TextEditor& field)
{
    try { const auto input = field.getText().trim().toStdString(); std::size_t used = 0; const auto value = std::stod(input, &used); if (used == input.size() && std::isfinite(value)) return value; }
    catch (const std::invalid_argument&) { return {}; } catch (const std::out_of_range&) { return {}; }
    return {};
}
project::Id newId() { return juce::Uuid().toString().toStdString(); }
class AutomationPanel final : public juce::Component, private juce::Timer {
public:
    explicit AutomationPanel(DesktopController& controller, std::function<void(project::Id)> showLane = {})
        : controller_(controller), curve_(controller), showLane_(std::move(showLane))
    {
        setSize(1000, 680); addAndMakeVisible(curve_);
        for (auto* combo : { &targets_, &lanes_, &points_, &mode_ }) addAndMakeVisible(combo);
        mode_.setTitle(text("오토메이션 기록 모드"));
        mode_.addItem("Read", static_cast<int>(AutomationRecordMode::read));
        mode_.addItem("Touch", static_cast<int>(AutomationRecordMode::touch));
        mode_.addItem("Latch", static_cast<int>(AutomationRecordMode::latch));
        mode_.addItem("Write", static_cast<int>(AutomationRecordMode::write));
        mode_.setSelectedId(static_cast<int>(AutomationRecordMode::read), juce::dontSendNotification);
        mode_.onChange = [this] {
            if (controller_.automationArmed()) controller_.cancelAutomationRecording();
            updateAvailability();
            repaint();
        };
        targets_.setTitle(text("오토메이션 대상")); lanes_.setTitle(text("편집할 오토메이션 레인")); points_.setTitle(text("선택할 오토메이션 포인트"));
        targets_.onChange = [this] { selectTarget(); }; lanes_.onChange = [this] { selectLane(); };
        points_.onChange = [this] { const int index = points_.getSelectedId() - 1; if (index >= 0 && index < static_cast<int>(pointIds_.size())) curve_.selectPoint(pointIds_[static_cast<std::size_t>(index)]); };
        for (auto* button : { &create_, &eraseLane_, &add_, &apply_, &erase_, &replace_, &clear_, &start_, &finish_, &cancel_, &undo_, &redo_, &play_, &rewind_ }) addAndMakeVisible(button);
        create_.onClick = [this] { const auto address = target(); if (address) { const auto id = newId(); if (controller_.editAutomation(project::CreateAutomationLane { id, *address }, controller_.snapshot())) preferredLane_ = id; refresh(); } };
        eraseLane_.onClick = [this] { const auto id = laneId(); if (!id.empty()) controller_.editAutomation(project::EraseAutomationLane { id }, observed_); refresh(); };
        add_.onClick = [this] { submitPoint(true); }; apply_.onClick = [this] { submitPoint(false); };
        erase_.onClick = [this] { if (!curve_.selectedPoint().empty()) controller_.editAutomation(project::EraseAutomationPoints { laneId(), { curve_.selectedPoint() } }, observed_); refresh(); };
        replace_.onClick = [this] { replaceRange(false); }; clear_.onClick = [this] { replaceRange(true); };
        undo_.onClick = [this] { controller_.execute(project::Undo {}); refresh(); }; redo_.onClick = [this] { controller_.execute(project::Redo {}); refresh(); };
        play_.onClick = [this] { controller_.playPause(); updateAvailability(); };
        rewind_.onClick = [this] { controller_.seek(0); updateAvailability(); };
        start_.onClick = [this] {
            if (const auto address = target()) controller_.armAutomationRecording(*address, mode(), recordValue_.getValue());
            updateAvailability();
        };
        finish_.onClick = [this] { controller_.finishAutomationRecording(); refresh(); };
        cancel_.onClick = [this] { controller_.cancelAutomationRecording(); refresh(); };
        const juce::String titles[] { text("포인트 위치 (박)"), text("포인트 값"), text("교체 시작 (박)"), text("교체 끝 (박)") };
        for (int index = 0; index < 4; ++index) {
            addAndMakeVisible(fields_[index]); fields_[index].setTitle(titles[index]); fields_[index].setInputRestrictions(24, index == 1 ? "0123456789.-" : "0123456789.");
            addAndMakeVisible(labels_[index]); labels_[index].setText(titles[index], juce::dontSendNotification); labels_[index].setColour(juce::Label::textColourId, workspaceColours::secondary);
            fields_[index].onTextChange = [this] { validationError_.clear(); };
        }
        fields_[0].setText("1", false); fields_[1].setText("0", false); fields_[2].setText("1", false); fields_[3].setText("5", false);
        addAndMakeVisible(recordValue_); recordValue_.setSliderStyle(juce::Slider::LinearHorizontal); recordValue_.setTextBoxStyle(juce::Slider::TextBoxRight, false, 90, 28);
        recordValue_.setTitle(text("기록할 오토메이션 값"));
        recordValue_.onDragStart = [this] { sliderGesture_ = newId(); };
        recordValue_.onDragEnd = [this] {
            if (const auto address = target()) controller_.endAutomationGesture(*address, sliderGesture_);
            sliderGesture_.clear();
        };
        recordValue_.onValueChange = [this] {
            const auto address = target();
            if (!address || !controller_.automationArmed()) return;

            const bool single = sliderGesture_.empty();
            const auto gesture = single ? newId() : sliderGesture_;
            if (controller_.recordAutomationControl(*address, recordValue_.getValue(), gesture) && single)
                controller_.endAutomationGesture(*address, gesture);
        };
        addAndMakeVisible(status_); status_.setColour(juce::Label::textColourId, workspaceColours::secondary);
        addAndMakeVisible(position_); position_.setTitle(text("오토메이션 재생 위치")); position_.setColour(juce::Label::textColourId, workspaceColours::secondary);
        curve_.onSelection = [this] {
            const auto current = controller_.snapshot();
            if (current.generation != observed_.generation || current.revision != observed_.revision) refresh(); else refreshInspector();
        };
        refresh(); startTimerHz(10);
    }
    ~AutomationPanel() override { stopTimer(); curve_.onSelection = {}; }
    void paint(juce::Graphics& g) override
    {
        g.fillAll(workspaceColours::surface); g.setColour(workspaceColours::text); g.setFont(juce::FontOptions(22.0f));
        g.drawText(text("오토메이션 · 편집과 기록"), 24, 12, 550, 36, juce::Justification::centredLeft);
        g.setFont(juce::FontOptions(12.0f)); g.setColour(workspaceColours::secondary);
        g.drawText(text("두 번 클릭: 포인트 추가 · 드래그: 위치·값 편집 · Esc: 조절 취소 · 박은 1부터 표시"), 24, 154, 952, 22, juce::Justification::centredLeft);
        g.drawText(text("범위 시작과 끝을 포함해 교체 · 고정 값은 위의 포인트 값 사용"), 24, 498, 940, 22, juce::Justification::centredLeft);
        const char* help = "Read · 기존 레인을 재생합니다.";
        switch (mode()) {
        case AutomationRecordMode::read: break;
        case AutomationRecordMode::touch: help = "Touch · 조절하는 동안 기록하고 놓으면 구간을 적용합니다."; break;
        case AutomationRecordMode::latch: help = "Latch · 첫 조절부터 정지할 때까지 마지막 값을 유지합니다."; break;
        case AutomationRecordMode::write: help = "Write · 시작부터 정지까지 현재 값을 기록합니다."; break;
        }
        g.drawText(text(help), 24, 578, 940, 22, juce::Justification::centredLeft);
    }
    void resized() override
    {
        undo_.setBounds(600, 16, 112, 30); redo_.setBounds(724, 16, 112, 30); play_.setBounds(848, 16, 128, 30);
        mode_.setBounds(310, 16, 112, 30);
        position_.setBounds(440, 18, 144, 28);
        targets_.setBounds(24, 64, 682, 30); create_.setBounds(720, 64, 256, 30);
        lanes_.setBounds(24, 110, 360, 30); points_.setBounds(398, 110, 384, 30); eraseLane_.setBounds(796, 110, 180, 30);
        curve_.setBounds(0, 182, 1000, 244);
        labels_[0].setBounds(24, 434, 166, 22); fields_[0].setBounds(24, 460, 166, 30);
        labels_[1].setBounds(206, 434, 166, 22); fields_[1].setBounds(206, 460, 166, 30);
        add_.setBounds(398, 460, 180, 30); apply_.setBounds(592, 460, 180, 30); erase_.setBounds(786, 460, 190, 30);
        labels_[2].setBounds(24, 520, 166, 22); fields_[2].setBounds(24, 544, 166, 28);
        labels_[3].setBounds(206, 520, 166, 22); fields_[3].setBounds(206, 544, 166, 28);
        replace_.setBounds(398, 544, 180, 28); clear_.setBounds(592, 544, 180, 28);
        rewind_.setBounds(786, 544, 190, 28);
        recordValue_.setBounds(24, 610, 440, 32); start_.setBounds(484, 610, 144, 32); finish_.setBounds(642, 610, 144, 32); cancel_.setBounds(800, 610, 176, 32);
        status_.setBounds(20, 648, 956, 26);
    }
private:
    AutomationRecordMode mode() const { return static_cast<AutomationRecordMode>(mode_.getSelectedId()); }

    std::optional<project::AutomationAddress> target() const
    {
        const int index = targets_.getSelectedId() - 1; if (index < 0 || index >= static_cast<int>(addresses_.size())) return {}; return addresses_[static_cast<std::size_t>(index)];
    }
    project::Id laneId() const { const int index = lanes_.getSelectedId() - 1; return index >= 0 && index < static_cast<int>(laneIds_.size()) ? laneIds_[static_cast<std::size_t>(index)] : project::Id {}; }
    std::optional<project::Ticks> ticks(const juce::TextEditor& field) const
    {
        const auto beat = number(field); if (!beat || *beat < 1) return {};
        const long double value = std::round((static_cast<long double>(*beat) - 1) * observed_.project->ticksPerQuarter);
        if (value > std::numeric_limits<std::int64_t>::max()) return {}; return project::Ticks { static_cast<std::int64_t>(value) };
    }
    void refresh()
    {
        const auto previousTarget = target(); const auto previousLane = preferredLane_.empty() ? laneId() : preferredLane_; preferredLane_.clear(); observed_ = controller_.snapshot();
        targets_.clear(juce::dontSendNotification); addresses_.clear(); targetNames_.clear();
        auto addTarget = [&](project::AutomationAddress address, juce::String name) { addresses_.push_back(std::move(address)); targetNames_.push_back(name); targets_.addItem(name, static_cast<int>(addresses_.size())); };
        for (const auto& id : observed_.project->trackOrder) {
            const auto& track = observed_.project->tracks.at(id); const auto name = juce::String(track.name);
            addTarget({ project::AutomationTarget::trackGain, id, {} }, name + text(" · 볼륨 dB"));
            addTarget({ project::AutomationTarget::trackPan, id, {} }, name + text(" · 팬 L/R"));
            for (std::size_t index = 0; index < track.pluginChain.size(); ++index) {
                const auto& pluginId = track.pluginChain[index];
                for (const auto& [parameter, label] : controller_.pluginParameters(pluginId))
                    addTarget({ project::AutomationTarget::pluginParameter, pluginId, parameter },
                        name + text(" · 플러그인 ") + juce::String(static_cast<int>(index) + 1) + " · " + label);
            }
        }
        if (previousTarget) { const auto found = std::find(addresses_.begin(), addresses_.end(), *previousTarget); if (found != addresses_.end()) targets_.setSelectedId(static_cast<int>(found - addresses_.begin()) + 1, juce::dontSendNotification); }
        if (!targets_.getSelectedId() && !addresses_.empty()) targets_.setSelectedId(1, juce::dontSendNotification);
        lanes_.clear(juce::dontSendNotification); laneIds_.clear();
        for (const auto& [id, lane] : observed_.project->automation) {
            const auto found = std::find(addresses_.begin(), addresses_.end(), project::automationAddress(lane)); laneIds_.push_back(id);
            const auto name = found == addresses_.end() ? text("없는 대상") : targetNames_[static_cast<std::size_t>(found - addresses_.begin())];
            lanes_.addItem(name, static_cast<int>(laneIds_.size())); if (id == previousLane) lanes_.setSelectedId(static_cast<int>(laneIds_.size()), juce::dontSendNotification);
        }
        if (lanes_.getSelectedId()) selectLane(); else selectTarget();
        refreshInspector(); updateAvailability();
    }
    void configureRecordValue()
    {
        const auto address = target(); if (!address || controller_.automationRecording()) return;
        double value = 0;
        if (address->target == project::AutomationTarget::trackGain) { recordValue_.setRange(-60, 6, 0.01); value = observed_.project->tracks.at(address->targetId).gainDb; }
        else if (address->target == project::AutomationTarget::trackPan) { recordValue_.setRange(-1, 1, 0.001); value = observed_.project->tracks.at(address->targetId).pan; }
        else {
            recordValue_.setRange(0, 1, 0.001);
            value = controller_.pluginParameterValue(address->targetId, address->parameterId).value_or(0.0f);
        }
        recordValue_.setValue(value, juce::dontSendNotification);
        if (curve_.selectedPoint().empty()) fields_[1].setText(juce::String(value, 6), false);
    }
    void selectTarget()
    {
        const auto address = target(); int selected = 0;
        if (address) for (std::size_t index = 0; index < laneIds_.size(); ++index) if (project::automationAddress(observed_.project->automation.at(laneIds_[index])) == *address) selected = static_cast<int>(index) + 1;
        lanes_.setSelectedId(selected, juce::dontSendNotification);
        updateCurve();
    }
    void selectLane()
    {
        const auto found = observed_.project->automation.find(laneId());
        if (found != observed_.project->automation.end()) {
            const auto address = project::automationAddress(found->second); const auto targetIndex = std::find(addresses_.begin(), addresses_.end(), address);
            if (targetIndex != addresses_.end()) targets_.setSelectedId(static_cast<int>(targetIndex - addresses_.begin()) + 1, juce::dontSendNotification);
        }
        updateCurve();
    }
    void updateCurve()
    {
        const auto id = laneId();
        curve_.setLane(id);
        if (showLane_) showLane_(id);
        configureRecordValue();
        refreshInspector();
        updateAvailability();
    }
    void refreshInspector()
    {
        const auto selected = curve_.selectedPoint(); const auto lane = observed_.project->automation.find(laneId()); points_.clear(juce::dontSendNotification); pointIds_.clear();
        if (lane == observed_.project->automation.end()) { shown_.reset(); shownId_.clear(); return; }
        std::vector<std::pair<project::Id, project::AutomationPoint>> ordered(lane->second.points.begin(), lane->second.points.end());
        std::sort(ordered.begin(), ordered.end(), [](const auto& a, const auto& b) { return a.second.position < b.second.position; });
        for (const auto& [id, point] : ordered) {
            pointIds_.push_back(id); points_.addItem(juce::String(static_cast<double>(point.position.value) / observed_.project->ticksPerQuarter + 1, 3) + text("박 · ") + juce::String(point.value, 3), static_cast<int>(pointIds_.size()));
            if (id == selected) points_.setSelectedId(static_cast<int>(pointIds_.size()), juce::dontSendNotification);
        }
        const auto point = lane->second.points.find(selected); if (point == lane->second.points.end()) { shown_.reset(); shownId_.clear(); return; }
        if (shownId_ == selected && shown_ == point->second) return;
        shownId_ = selected; shown_ = point->second; fields_[0].setText(juce::String(static_cast<double>(point->second.position.value) / observed_.project->ticksPerQuarter + 1, 6), false);
        fields_[1].setText(juce::String(point->second.value, 6), false);
    }
    void submitPoint(bool create)
    {
        const auto position = ticks(fields_[0]); const auto value = number(fields_[1]);
        if (!position || !value) { invalid(); return; } validationError_.clear();
        const auto id = create ? newId() : curve_.selectedPoint();
        if (controller_.editAutomation(project::PutAutomationPoint { laneId(), id, { *position, *value }, create ? project::PutMode::create : project::PutMode::replace }, observed_)) {
            refresh(); curve_.selectPoint(id);
        } else updateAvailability();
    }
    void replaceRange(bool erase)
    {
        const auto begin = ticks(fields_[2]), end = ticks(fields_[3]); const auto value = number(fields_[1]);
        if (!begin || !end || (!erase && !value)) { invalid(); return; }
        std::map<project::Id, project::AutomationPoint> points;
        if (!erase) { points.emplace(newId(), project::AutomationPoint { *begin, *value }); if (*end != *begin) points.emplace(newId(), project::AutomationPoint { *end, *value }); }
        validationError_.clear(); controller_.editAutomation(project::ReplaceAutomationRange { laneId(), *begin, *end, std::move(points) }, observed_); refresh();
    }
    void invalid() { validationError_ = text("박은 1 이상, 값은 유한한 숫자로 입력해주세요."); updateAvailability(); }
    void updateAvailability()
    {
        const bool available = !controller_.busy() && !controller_.inputActive(); const bool hasLane = observed_.project->automation.contains(laneId());
        create_.setEnabled(available && target().has_value() && !hasLane); eraseLane_.setEnabled(available && hasLane);
        for (auto* component : std::vector<juce::Component*> { &targets_, &lanes_, &points_, &curve_, &fields_[0], &fields_[1], &fields_[2], &fields_[3] }) component->setEnabled(available);
        add_.setEnabled(available && hasLane); apply_.setEnabled(available && hasLane && !curve_.selectedPoint().empty()); erase_.setEnabled(apply_.isEnabled());
        replace_.setEnabled(available && hasLane); clear_.setEnabled(available && hasLane); undo_.setEnabled(available && controller_.canUndo()); redo_.setEnabled(available && controller_.canRedo());
        const bool armed = controller_.automationArmed();
        const bool hasRecording = controller_.automationRecording();
        const bool canArm = available && mode() != AutomationRecordMode::read && target().has_value();
        targets_.setEnabled(available && !armed);
        lanes_.setEnabled(available && !armed);
        mode_.setEnabled(!hasRecording && !controller_.inputActive());
        recordValue_.setEnabled(canArm || controller_.automationWriting());
        start_.setButtonText(mode() == AutomationRecordMode::write ? text("기록 시작") : text("기록 준비"));
        start_.setEnabled(canArm && !armed && controller_.playing());
        finish_.setButtonText(armed && !hasRecording ? text("준비 해제") : text("기록 완료"));
        finish_.setEnabled(armed || hasRecording);
        cancel_.setEnabled(armed || hasRecording);
        rewind_.setEnabled(available);
        play_.setButtonText(controller_.playing() ? text("정지") : text("재생"));
        position_.setText(juce::String(controller_.positionSeconds(), 3) + text("초"), juce::dontSendNotification);
        status_.setText(validationError_.isEmpty() ? controller_.status() : validationError_, juce::dontSendNotification);
    }
    void timerCallback() override
    {
        const auto current = controller_.snapshot();
        if (current.generation != observed_.generation || current.revision != observed_.revision) refresh();
        else { curve_.synchronize(); updateAvailability(); }
    }
    DesktopController& controller_;
    project::ProjectSnapshot observed_;
    AutomationCurveView curve_;
    std::function<void(project::Id)> showLane_;
    juce::ComboBox targets_, lanes_, points_, mode_;
    project::Id sliderGesture_;
    std::vector<project::AutomationAddress> addresses_;
    std::vector<juce::String> targetNames_;
    std::vector<project::Id> laneIds_, pointIds_;
    project::Id preferredLane_, shownId_;
    std::optional<project::AutomationPoint> shown_;
    juce::TextEditor fields_[4]; juce::Label labels_[4], status_, position_; juce::Slider recordValue_; juce::String validationError_;
    juce::TextButton create_ { text("선택 대상 레인 만들기") }, eraseLane_ { text("레인 삭제") }, add_ { text("포인트 추가") }, apply_ { text("선택 포인트 적용") }, erase_ { text("선택 포인트 삭제") },
        replace_ { text("범위 값을 고정") }, clear_ { text("범위 지우기") }, start_ { text("기록 시작") }, finish_ { text("기록 완료") }, cancel_ { text("기록 취소") },
        undo_ { text("실행 취소") }, redo_ { text("다시 실행") }, play_ { text("재생") }, rewind_ { text("처음으로") };
};
class AutomationWindow final : public juce::DialogWindow {
public:
    explicit AutomationWindow(DesktopController& controller) : DialogWindow(text("오토메이션"), workspaceColours::surface, true), controller_(controller)
    { setUsingNativeTitleBar(true); setContentOwned(new AutomationPanel(controller), true); centreWithSize(getWidth(), getHeight()); setVisible(true); }
    void closeButtonPressed() override { if (controller_.automationRecording() && !controller_.finishAutomationRecording()) return; setVisible(false); }
private:
    DesktopController& controller_;
};
}
std::unique_ptr<juce::Component> createAutomationPanel(DesktopController& controller, std::function<void(project::Id)> showLane)
{
    return std::make_unique<AutomationPanel>(controller, std::move(showLane));
}

std::unique_ptr<juce::DialogWindow> createAutomationWindow(DesktopController& controller) { return std::make_unique<AutomationWindow>(controller); }
}
