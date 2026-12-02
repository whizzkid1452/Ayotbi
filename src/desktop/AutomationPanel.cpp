#include "AutomationPanel.h"

#include "AutomationCurveView.h"
#include "WorkspaceColours.h"

#include <cmath>
#include <limits>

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
    static constexpr int stackedWidth = 740;
    static constexpr int wideHeight = 504;
    static constexpr int stackedHeight = 840;

    explicit AutomationPanel(DesktopController& controller, std::function<void(project::Id)> showLane = {},
        const ShortcutSettings& shortcuts = ShortcutSettings::defaults())
        : controller_(controller), curve_(controller, shortcuts), showLane_(std::move(showLane))
    {
        getProperties().set("detailFlexible", true);
        getProperties().set("detailMinimumHeight", wideHeight);
        getProperties().set("detailStackedWidth", stackedWidth);
        getProperties().set("detailStackedHeight", stackedHeight);
        addAndMakeVisible(curve_);
        for (auto* combo : { &targets_, &lanes_, &points_, &mode_ }) addAndMakeVisible(combo);
        mode_.setTitle(text("오토메이션 기록 모드"));
        start_.setTitle(text("오토메이션 기록 시작 또는 준비"));
        finish_.setTitle(text("오토메이션 기록 완료 또는 준비 해제"));
        cancel_.setTitle(text("오토메이션 기록 취소"));
        targets_.setTextWhenNothingSelected(text("편집할 대상 선택"));
        targets_.setTextWhenNoChoicesAvailable(text("먼저 트랙을 추가하세요"));
        lanes_.setTextWhenNothingSelected(text("선택한 대상의 레인이 없습니다"));
        points_.setTextWhenNothingSelected(text("곡선에서 포인트 선택"));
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
        for (auto* label : { &panelTitle_, &laneTitle_, &editorTitle_, &recordTitle_, &modeHelp_, &recordState_, &pointTitle_, &rangeTitle_ }) {
            addAndMakeVisible(*label);
            label->setColour(juce::Label::textColourId, workspaceColours::text);
        }
        panelTitle_.setText(text("오토메이션"), juce::dontSendNotification);
        panelTitle_.setFont(workspaceColours::titleFont());
        laneTitle_.setText(text("대상과 레인"), juce::dontSendNotification);
        recordTitle_.setText(text("기록 모드"), juce::dontSendNotification);
        pointTitle_.setText(text("포인트 편집"), juce::dontSendNotification);
        rangeTitle_.setText(text("범위 편집"), juce::dontSendNotification);
        position_.setFont(workspaceColours::numericFont(workspaceColours::bodySize));
        modeHelp_.setColour(juce::Label::textColourId, workspaceColours::secondary);

        setSize(1000, wideHeight);
        refresh();
        startTimerHz(10);
    }
    ~AutomationPanel() override { stopTimer(); curve_.onSelection = {}; }
    void paint(juce::Graphics& g) override
    {
        g.fillAll(workspaceColours::background);
        g.setColour(workspaceColours::surface);
        g.fillRoundedRectangle(laneArea_.toFloat(), 5.0f);
        g.fillRoundedRectangle(editorArea_.toFloat(), 5.0f);
    }

    void resized() override
    {
        constexpr int padding = 12;
        constexpr int gap = 8;
        auto area = getLocalBounds().reduced(padding);
        auto transport = area.removeFromTop(28);
        const auto buttonWidth = juce::jmin(74, transport.getWidth() / 6);
        for (auto* button : { &play_, &redo_, &undo_, &rewind_ }) {
            button->setBounds(transport.removeFromRight(buttonWidth));
            transport.removeFromRight(gap);
        }
        position_.setBounds(transport.removeFromRight(84));
        panelTitle_.setBounds(transport);
        status_.setBounds(area.removeFromTop(24));
        area.removeFromTop(gap);

        if (getWidth() >= stackedWidth) {
            laneArea_ = area.removeFromLeft(juce::jlimit(268, 336, area.getWidth() / 3));
            area.removeFromLeft(gap);
        } else {
            laneArea_ = area.removeFromTop(320);
            area.removeFromTop(gap);
        }
        editorArea_ = area;

        auto lane = laneArea_.reduced(padding);
        laneTitle_.setBounds(lane.removeFromTop(24));
        targets_.setBounds(lane.removeFromTop(28));
        lane.removeFromTop(gap);
        lanes_.setBounds(lane.removeFromTop(28));
        lane.removeFromTop(gap);
        placeRow(lane.removeFromTop(28), { &create_, &eraseLane_ });
        lane.removeFromTop(14);
        auto modeHeader = lane.removeFromTop(24);
        recordState_.setBounds(modeHeader.removeFromRight(100));
        recordTitle_.setBounds(modeHeader);
        mode_.setBounds(lane.removeFromTop(28));
        modeHelp_.setBounds(lane.removeFromTop(38));
        recordValue_.setBounds(lane.removeFromTop(30));
        lane.removeFromTop(gap);
        placeRow(lane.removeFromTop(28), { &start_, &finish_, &cancel_ });

        auto editor = editorArea_.reduced(padding);
        auto selection = editor.removeFromTop(28);
        points_.setBounds(selection.removeFromRight(selection.getWidth() / 2));
        editorTitle_.setBounds(selection);
        editor.removeFromTop(gap);
        auto inspector = editor.removeFromBottom(184);
        curve_.setBounds(editor.withTrimmedBottom(gap));

        pointTitle_.setBounds(inspector.removeFromTop(18));
        placeRow(inspector.removeFromTop(16), { &labels_[0], &labels_[1] });
        placeRow(inspector.removeFromTop(26), { &fields_[0], &fields_[1] });
        inspector.removeFromTop(4);
        placeRow(inspector.removeFromTop(26), { &add_, &apply_, &erase_ });
        inspector.removeFromTop(6);
        rangeTitle_.setBounds(inspector.removeFromTop(18));
        placeRow(inspector.removeFromTop(16), { &labels_[2], &labels_[3] });
        placeRow(inspector.removeFromTop(26), { &fields_[2], &fields_[3] });
        inspector.removeFromTop(4);
        placeRow(inspector.removeFromTop(24), { &replace_, &clear_ });
    }

private:
    static void placeRow(juce::Rectangle<int> row, std::initializer_list<juce::Component*> controls)
    {
        constexpr int gap = 6;
        auto remaining = static_cast<int>(controls.size());
        for (auto* control : controls) {
            const auto width = (row.getWidth() - gap * (remaining - 1)) / remaining;
            control->setBounds(row.removeFromLeft(width));
            row.removeFromLeft(gap);
            --remaining;
        }
    }

    juce::String modeHelp() const
    {
        switch (mode()) {
        case AutomationRecordMode::read: return text("기존 레인을 재생합니다.");
        case AutomationRecordMode::touch: return text("조절하는 동안만 기록합니다.");
        case AutomationRecordMode::latch: return text("정지할 때까지 마지막 값을 유지합니다.");
        case AutomationRecordMode::write: return text("시작부터 정지까지 현재 값을 기록합니다.");
        }
        return {};
    }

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
        const bool available = !controller_.busy() && !controller_.inputActive() && !controller_.editingLocked();
        const bool hasLane = observed_.project->automation.contains(laneId());
        const bool armed = controller_.automationArmed();
        const bool hasRecording = controller_.automationRecording();
        const bool canEdit = available && !armed && !hasRecording;
        const bool canArm = available && mode() != AutomationRecordMode::read && target().has_value();
        const bool canEditLane = canEdit && hasLane;

        create_.setEnabled(canEdit && target().has_value() && !hasLane);
        eraseLane_.setEnabled(canEditLane);
        targets_.setEnabled(canEdit && !addresses_.empty());
        lanes_.setEnabled(canEdit && !laneIds_.empty());
        points_.setEnabled(canEditLane && !pointIds_.empty());
        curve_.setEnabled(canEditLane);
        for (auto& field : fields_) field.setEnabled(canEditLane);
        add_.setEnabled(canEditLane);
        apply_.setEnabled(canEditLane && !curve_.selectedPoint().empty());
        erase_.setEnabled(apply_.isEnabled());
        replace_.setEnabled(canEditLane);
        clear_.setEnabled(canEditLane);
        undo_.setEnabled(canEdit && controller_.canUndo());
        redo_.setEnabled(canEdit && controller_.canRedo());

        mode_.setEnabled(available && !hasRecording);
        modeHelp_.setText(modeHelp(), juce::dontSendNotification);
        recordState_.setText(hasRecording ? text("기록 중") : armed ? text("기록 준비") : text("대기"), juce::dontSendNotification);
        recordState_.setColour(juce::Label::textColourId, hasRecording ? workspaceColours::recordColour
            : armed ? workspaceColours::accent : workspaceColours::secondary);
        recordValue_.setEnabled(canArm || controller_.automationWriting());
        start_.setButtonText(mode() == AutomationRecordMode::write ? text("시작") : text("준비"));
        start_.setEnabled(canArm && !armed && controller_.playing());
        finish_.setButtonText(armed && !hasRecording ? text("해제") : text("완료"));
        finish_.setEnabled(armed || hasRecording);
        cancel_.setEnabled(armed || hasRecording);
        rewind_.setEnabled(canEdit);
        play_.setEnabled(available || controller_.playing());
        play_.setButtonText(controller_.playing() ? text("정지") : text("재생"));

        editorTitle_.setText(hasLane ? lanes_.getText() : text("편집할 레인 없음"), juce::dontSendNotification);
        position_.setText(juce::String(controller_.positionSeconds(), 3) + text("초"), juce::dontSendNotification);
        status_.setColour(juce::Label::textColourId, validationError_.isEmpty() ? workspaceColours::secondary : workspaceColours::warningColour);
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
    juce::Rectangle<int> laneArea_, editorArea_;
    juce::TextEditor fields_[4];
    juce::Label labels_[4], status_, position_, panelTitle_, laneTitle_, editorTitle_;
    juce::Label recordTitle_, modeHelp_, recordState_, pointTitle_, rangeTitle_;
    juce::Slider recordValue_;
    juce::String validationError_;
    juce::TextButton create_ { text("레인 만들기") }, eraseLane_ { text("레인 삭제") }, add_ { text("포인트 추가") }, apply_ { text("선택 포인트 적용") }, erase_ { text("선택 포인트 삭제") },
        replace_ { text("범위 값을 고정") }, clear_ { text("범위 지우기") }, start_ { text("준비") }, finish_ { text("완료") }, cancel_ { text("취소") },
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
std::unique_ptr<juce::Component> createAutomationPanel(DesktopController& controller, std::function<void(project::Id)> showLane,
    const ShortcutSettings& shortcuts)
{
    return std::make_unique<AutomationPanel>(controller, std::move(showLane), shortcuts);
}

std::unique_ptr<juce::DialogWindow> createAutomationWindow(DesktopController& controller) { return std::make_unique<AutomationWindow>(controller); }
}
