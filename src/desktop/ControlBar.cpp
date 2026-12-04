#include "ControlBar.h"
#include "MeterMenu.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace ayotbi::desktop {
namespace {

using namespace workspaceColours;

juce::String tr(const char* text) { return juce::String::fromUTF8(text); }

struct MusicalUnits {
    std::int64_t bar, beat, sixteenth;
};

// The tempo and meter points in effect at a position. The maps always start at tick 0.
template<typename Point>
const Point& pointAt(const std::vector<Point>& points, project::Ticks position)
{
    const auto next = std::ranges::upper_bound(points, position, {}, &Point::position);
    return next == points.begin() ? points.front() : *std::prev(next);
}

MusicalUnits unitsOf(const project::Project& project, project::Ticks position = {})
{
    const auto quarter = static_cast<std::int64_t>(project.ticksPerQuarter);
    const auto& meter = pointAt(project.timeSignatures, position);
    const auto beat = quarter * 4 / std::max(1, meter.denominator);
    const auto found = project::barAt(project, position);
    const auto bar = found ? found->length.value : beat * meter.numerator;
    return { std::max<std::int64_t>(1, bar), std::max<std::int64_t>(1, beat), std::max<std::int64_t>(1, quarter / 4) };
}

// The start of the zero-based bar index, following every meter change.
std::optional<std::int64_t> barStart(const project::Project& project, std::int64_t index)
{
    std::int64_t first = 0;
    for (auto meter = project.timeSignatures.begin(); meter != project.timeSignatures.end(); ++meter) {
        const auto length = project::barAt(project, meter->position);
        if (!length || length->length.value <= 0) return {};
        const auto next = std::next(meter);
        const auto bars = next == project.timeSignatures.end() ? std::numeric_limits<std::int64_t>::max()
                                                               : (next->position.value - meter->position.value) / length->length.value;
        if (index - first < bars) {
            if (index - first > (std::numeric_limits<std::int64_t>::max() - meter->position.value) / length->length.value) return {};
            return meter->position.value + (index - first) * length->length.value;
        }
        first += bars;
    }
    return {};
}

juce::String musicalPosition(const project::Project& project, std::int64_t ticks)
{
    ticks = std::max<std::int64_t>(0, ticks);
    const auto bar = project::barAt(project, { ticks });
    if (!bar) return {};
    const auto units = unitsOf(project, { ticks });
    const auto offset = ticks - bar->start.value;
    return juce::String(project::barNumber(project, *bar)) + ". " + juce::String(offset / units.beat + 1) + ". "
        + juce::String(offset % units.beat / units.sixteenth + 1);
}

std::optional<double> parseMusicalPosition(const project::Project& project, const juce::String& input)
{
    auto parts = juce::StringArray::fromTokens(input.trim(), ". :", {});
    parts.removeEmptyStrings();
    if (parts.isEmpty() || parts.size() > 3) return {};
    const auto barDigits = parts[0].startsWithChar('-') ? parts[0].substring(1) : parts[0];
    if (barDigits.isEmpty() || !barDigits.containsOnly("0123456789") || barDigits.length() > 9) return {};
    for (int index = 1; index < parts.size(); ++index)
        if (!parts[index].containsOnly("0123456789") || parts[index].length() > 9) return {};

    const auto origin = project::barAt(project, project.barOne);
    if (!origin) return {};
    const auto barIndex = parts[0].getLargeIntValue() + origin->index - 1;
    if (barIndex < 0) return {};
    const auto value = [&](int index) { return index < parts.size() ? std::max<std::int64_t>(1, parts[index].getLargeIntValue()) : 1; };
    const auto start = barStart(project, barIndex);
    if (!start) return {};
    const auto units = unitsOf(project, { *start });
    return static_cast<double>(*start + (value(1) - 1) * units.beat + (value(2) - 1) * units.sixteenth);
}

juce::String clockTime(double seconds)
{
    seconds = std::max(0.0, seconds);
    const auto minutes = static_cast<int>(seconds / 60.0);
    return juce::String(minutes).paddedLeft('0', 2) + ":" + juce::String(seconds - minutes * 60.0, 3).paddedLeft('0', 6);
}

}

ControlBar::ControlBar(DesktopController& controller) : controller_(controller), grid_(controller)
{
    setTitle(tr("컨트롤 바"));
    for (auto* component : std::initializer_list<juce::Component*> { &tempo_, &meter_, &click_, &rewind_, &play_, &stop_, &record_,
             &position_, &time_, &loop_, &loopBegin_, &loopEnd_, &punch_, &grid_, &computerKeys_ })
        addAndMakeVisible(component);

    tempo_.setRange(project::minEditableBpm, project::maxEditableBpm);
    tempo_.valuePerPixel = 0.5;
    tempo_.fineValuePerPixel = 0.01;
    tempo_.keyStep = 1.0;
    tempo_.format = [](double value) { return juce::String(value, 2); };
    tempo_.setTooltip(tr("템포(BPM) · 위아래로 드래그해 바꾸고 Shift로 세밀하게 조절합니다. 더블클릭해 직접 입력합니다."));
    tempo_.onCommit = [this](double bpm) {
        if (!available()) { refresh(); return; }
        const auto source = controller_.snapshot();
        const auto position = activeTempo(*source.project).position;
        if (!controller_.editTempo(std::round(bpm * 100.0) / 100.0, source, position)) refresh();
    };

    meter_.setTooltip(tr("박자표 · 자주 쓰는 박자표를 고르거나 직접 입력합니다."));
    meter_.onClick = [this] { showMeterMenu(); };

    click_.setTitle(tr("메트로놈"));
    click_.onClick = [this] {
        controller_.setMetronome(controller_.metronome() == MetronomeMode::off ? enabledClickMode_ : MetronomeMode::off);
    };
    click_.onPopupMenu = [this] { showMetronomeMenu(); };

    rewind_.setTitle(tr("처음으로"));
    rewind_.onClick = [this] { controller_.seek(0); };

    play_.setTitle(tr("재생"));
    stop_.setTitle(tr("정지"));
    record_.setTitle(tr("녹음"));
    showShortcutHints(ShortcutSettings::defaults());
    stop_.setTooltip(tr("정지 · 다시 누르면 처음으로 이동합니다."));
    play_.onClick = [this] { controller_.playPause(); };
    stop_.onClick = [this] {
        if (!controller_.playing()) controller_.seek(0);
        controller_.stop();
    };
    record_.onClick = [this] { if (onRecord) onRecord(); };

    position_.setTooltip(tr("재생 위치(마디.박.16분) · 더블클릭해 이동할 위치를 입력합니다."));
    position_.draggable = false;
    position_.setMouseCursor(juce::MouseCursor::NormalCursor);
    position_.format = [this](double ticks) { return musicalPosition(*controller_.snapshot().project, static_cast<std::int64_t>(ticks)); };
    position_.parse = [this](const juce::String& input) { return parseMusicalPosition(*controller_.snapshot().project, input); };
    position_.setRange(0, 1.0e12);
    position_.onCommit = [this](double ticks) {
        const auto source = controller_.snapshot();
        controller_.seek(project::secondsAtTicks(*source.project, { static_cast<std::int64_t>(ticks) }));
    };

    time_.setFont(juce::Font(numericFont(bodySize)));
    time_.setColour(juce::Label::textColourId, secondary);
    time_.setJustificationType(juce::Justification::centred);
    time_.setTooltip(tr("재생 위치(분:초)"));

    loop_.onClick = [this] { controller_.togglePlaybackLoop(); };
    punch_.onClick = [this] { controller_.togglePunchRecording(); };
    for (auto* field : { &loopBegin_, &loopEnd_ }) {
        field->format = position_.format;
        field->parse = position_.parse;
        field->setRange(0, 1.0e12);
        const bool begin = field == &loopBegin_;
        field->setTooltip(begin ? tr("루프 시작 · 드래그해 박 단위로 옮기거나 더블클릭해 입력합니다.")
                                : tr("루프 끝 · 드래그해 박 단위로 옮기거나 더블클릭해 입력합니다."));
        field->onCommit = [this, begin](double ticks) { commitLoop(begin, ticks); };
    }

    grid_.setTooltip(tr("스냅 격자 · 클립과 노트를 옮길 때 맞출 간격입니다."));
    computerKeys_.setTooltip(tr("Ayotbi Keyboard로 입력을 시작한 뒤 A·W·S·E·D·F·T·G·Y·H·U·J·K로 연주합니다."));
    computerKeys_.onClick = [this] {
        if (onComputerKeysChanged) onComputerKeysChanged(computerKeys_.getToggleState());
    };
    refresh();
}

bool ControlBar::performShortcut(ShortcutAction action)
{
    const auto click = [](juce::Button& button) {
        if (button.isEnabled() && button.onClick) button.onClick();
    };
    switch (action) {
        case ShortcutAction::playPause: click(play_); return true;
        case ShortcutAction::record:
            if (controller_.inputActive()) controller_.stopInput();
            else click(record_);
            return true;
        case ShortcutAction::goToBeginning: click(rewind_); return true;
        case ShortcutAction::stop: controller_.stop(); return true;
        case ShortcutAction::cycle: click(loop_); return true;
        case ShortcutAction::metronome: click(click_); return true;
        case ShortcutAction::autopunch: click(punch_); return true;
        case ShortcutAction::goToPosition:
            if (position_.isEnabled()) position_.beginTextEdit();
            return true;
        case ShortcutAction::keyboard:
            if (computerKeys_.isEnabled()) {
                const bool enabled = !computerKeysEnabled();
                computerKeys_.setToggleState(enabled, juce::dontSendNotification);
                if (onComputerKeysChanged) onComputerKeysChanged(enabled);
            }
            return true;
        default: return false;
    }
}

void ControlBar::showShortcutHints(const ShortcutSettings& shortcuts)
{
    const auto hint = [&](juce::SettableTooltipClient& control, const char* text, ShortcutAction action) {
        const auto key = shortcuts.keyFor(action);
        control.setTooltip(tr(text) + (key.isValid() ? tr(" · ") + key.getTextDescriptionWithIcons() : juce::String {}));
    };
    hint(play_, "재생·정지", ShortcutAction::playPause);
    hint(rewind_, "곡의 처음으로 이동합니다.", ShortcutAction::goToBeginning);
    hint(record_, "준비한 트랙에서 녹음합니다.", ShortcutAction::record);
    hint(click_, "메트로놈 · 오른쪽 클릭으로 모드와 카운트인을 고릅니다.", ShortcutAction::metronome);
    hint(loop_, "루프 재생 켜기·끄기 · 눈금을 드래그해 구간을 정합니다.", ShortcutAction::cycle);
    hint(punch_, "펀치 녹음 · 루프 구간 안에서만 녹음합니다.", ShortcutAction::autopunch);
}

bool ControlBar::available() const
{
    return !controller_.busy() && !controller_.inputActive() && !controller_.editingLocked();
}

void ControlBar::refresh()
{
    const auto source = controller_.snapshot();
    const auto& project = *source.project;
    const bool ready = available();
    tempo_.setEnabled(ready);
    meter_.setEnabled(ready);
    showTimeMap(project);

    const auto mode = controller_.metronome();
    if (mode != MetronomeMode::off) enabledClickMode_ = mode;
    click_.setToggleState(mode != MetronomeMode::off, juce::dontSendNotification);
    click_.setEnabled(!controller_.editingLocked() && !controller_.inputActive());

    const auto units = unitsOf(project);
    const auto loop = controller_.playbackLoop();
    loop_.setToggleState(loop && loop->enabled, juce::dontSendNotification);
    punch_.setToggleState(controller_.punchRange().has_value(), juce::dontSendNotification);
    loop_.setEnabled(ready);
    punch_.setEnabled(ready && loop.has_value());
    for (auto* field : { &loopBegin_, &loopEnd_ }) {
        field->setEnabled(ready && loop.has_value());
        field->valuePerPixel = static_cast<double>(units.beat) / 4.0;
        field->fineValuePerPixel = static_cast<double>(units.sixteenth) / 4.0;
        field->keyStep = static_cast<double>(units.beat);
    }
    loopBegin_.setValue(loop ? static_cast<double>(loop->begin.value) : 0.0);
    loopEnd_.setValue(loop ? static_cast<double>(loop->end.value) : static_cast<double>(units.bar * 4));
    grid_.refresh();
    tick();
}

void ControlBar::tick()
{
    const bool playing = controller_.playing();
    rewind_.setEnabled(!controller_.inputActive() && !controller_.busy());
    play_.setToggleState(playing, juce::dontSendNotification);
    play_.setTitle(playing ? tr("일시 정지") : tr("재생"));

    const bool recording = controller_.recording();
    record_.setToggleState(recording, juce::dontSendNotification);
    record_.setTitle(recording ? tr("녹음 정지") : tr("녹음"));
    record_.setEnabled(recording || (!controller_.busy() && !controller_.editingLocked()));

    const bool canPlayKeys = controller_.performanceKeyboardAvailable();
    computerKeys_.setEnabled(canPlayKeys);
    if (!canPlayKeys) computerKeys_.setToggleState(false, juce::dontSendNotification);

    const auto source = controller_.snapshot();
    showTimeMap(*source.project);
    if (position_.editing()) return;
    const auto seconds = std::max(0.0, controller_.positionSeconds());
    if (const auto ticks = project::ticksAtSeconds(*source.project, seconds)) position_.setValue(static_cast<double>(ticks->value));
    time_.setText(clockTime(seconds), juce::dontSendNotification);
}

void ControlBar::commitLoop(bool begin, double ticks)
{
    const auto source = controller_.snapshot();
    const auto units = unitsOf(*source.project);
    const auto snapped = static_cast<std::int64_t>(std::llround(ticks / static_cast<double>(units.sixteenth))) * units.sixteenth;
    const auto loop = controller_.playbackLoop();
    auto first = loop ? loop->begin.value : 0;
    auto last = loop ? loop->end.value : units.bar * 4;
    if (begin) first = std::max<std::int64_t>(0, snapped);
    else last = snapped;
    if (last <= first) {
        if (onStatus) onStatus(tr("루프의 끝은 시작보다 뒤에 있어야 합니다."));
        refresh();
        return;
    }
    if (!controller_.setPlaybackLoop({ first }, { last })) refresh();
}

project::Ticks ControlBar::playheadTicks(const project::Project& project) const
{
    return project::ticksAtSeconds(project, std::max(0.0, controller_.positionSeconds())).value_or(project::Ticks {});
}

const project::TempoPoint& ControlBar::activeTempo(const project::Project& project) const
{
    return pointAt(project.tempoMap, playheadTicks(project));
}

const project::TimeSignature& ControlBar::activeMeter(const project::Project& project) const
{
    return pointAt(project.timeSignatures, playheadTicks(project));
}

// The tempo and meter fields follow the playhead, like the control bar in a DAW with a tempo map.
void ControlBar::showTimeMap(const project::Project& project)
{
    if (!tempo_.editing()) tempo_.setValue(activeTempo(project).bpm);
    const auto& meter = activeMeter(project);
    meter_.setButtonText(juce::String(meter.numerator) + "/" + juce::String(meter.denominator));
}

void ControlBar::showMeterMenu()
{
    const auto source = controller_.snapshot();
    const auto& current = activeMeter(*source.project);
    auto menu = makeMeterMenu(*this, controller_, source, current.position, available());
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(meter_));
}

void ControlBar::showMetronomeMenu()
{
    juce::PopupMenu menu;
    menu.addSectionHeader(tr("메트로놈"));
    for (const auto& [mode, label] : { std::pair { MetronomeMode::off, "끄기" },
             { MetronomeMode::playbackAndRecording, "재생 및 녹음 중" }, { MetronomeMode::recordingOnly, "녹음 중에만" } }) {
        menu.addItem(tr(label), available(), mode == controller_.metronome(),
            [safe = juce::Component::SafePointer(this), choice = mode] { if (safe) safe->controller_.setMetronome(choice); });
    }
    menu.addSectionHeader(tr("녹음 카운트인"));
    for (const auto& [mode, label] : { std::pair { engine::RecordingCountIn::off, "끄기" },
             { engine::RecordingCountIn::oneBar, "1마디" }, { engine::RecordingCountIn::twoBars, "2마디" } }) {
        menu.addItem(tr(label), available(), mode == controller_.recordingCountIn(),
            [safe = juce::Component::SafePointer(this), choice = mode] { if (safe) safe->controller_.setRecordingCountIn(choice); });
    }
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(click_));
}

void ControlBar::paint(juce::Graphics& g)
{
    g.fillAll(surface);
    g.setColour(separator);
    for (const auto x : dividers_) g.fillRect(x, 10, 1, getHeight() - 20);
    g.setFont(captionFont());
    g.setColour(secondary);
    g.drawText(tr("마디 · 박"), position_.getX(), 5, position_.getWidth(), 16, juce::Justification::centred);
    g.drawText(tr("재생 위치"), time_.getX(), 5, time_.getWidth(), 16, juce::Justification::centred);
    g.drawText("BPM", tempo_.getRight() + 4, 0, 30, getHeight(), juce::Justification::centredLeft);
}

void ControlBar::resized()
{
    dividers_.clear();
    auto row = getLocalBounds().withSizeKeepingCentre(getWidth() - 20, 30);
    const auto place = [&row](juce::Component& component, int width, int gap = 4) {
        component.setBounds(row.removeFromLeft(width));
        row.removeFromLeft(gap);
    };
    const auto divide = [&] {
        row.removeFromLeft(6);
        dividers_.push_back(row.getX());
        row.removeFromLeft(11);
    };

    place(rewind_, 32);
    place(play_, 32);
    place(stop_, 32);
    place(record_, 32);
    divide();
    place(position_, 92, 8);
    place(time_, 76);
    for (auto* field : std::initializer_list<juce::Component*> { &position_, &time_ })
        field->setTopLeftPosition(field->getX(), 23);
    divide();
    place(tempo_, 68, 34);
    place(meter_, 46);
    place(click_, 36);
    divide();
    place(loop_, 52);
    place(loopBegin_, 84);
    place(loopEnd_, 84);
    place(punch_, 52);
    divide();
    grid_.setBounds(row.removeFromLeft(juce::jmin(132, row.getWidth())));
    row.removeFromLeft(8);
    computerKeys_.setBounds(row.removeFromLeft(juce::jmin(112, row.getWidth())));
    loop_.setClickingTogglesState(false);
    punch_.setClickingTogglesState(false);
}

}
