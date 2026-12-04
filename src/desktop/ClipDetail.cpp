#include "ClipDetail.h"
#include "PianoRollPanel.h"
#include "TrackColour.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>

namespace ayotbi::desktop {
namespace {

using namespace workspaceColours;

juce::String tr(const char* text) { return juce::String::fromUTF8(text); }

}

ClipDetail::ClipDetail(DesktopController& controller, Timeline& timeline) : controller_(controller), timeline_(timeline)
{
    setSize(1000, 360);
    getProperties().set("detailFlexible", true);
    getProperties().set("detailMinimumHeight", 160);
    for (auto* component : std::initializer_list<juce::Component*> { &heading_, &info_, &gainLabel_, &fadeInLabel_, &fadeOutLabel_,
             &hint_, &startLabel_, &endLabel_, &start_, &end_, &gain_, &fadeIn_, &fadeOut_, &split_, &erase_, &crossfade_, &sampleTiming_, &warp_, &normalize_, &slip_, &chooser_ })
        addChildComponent(component);

    heading_.setFont(strongFont(labelSize));
    info_.setFont(bodyFont());
    info_.setColour(juce::Label::textColourId, secondary);
    hint_.setFont(bodyFont());
    hint_.setColour(juce::Label::textColourId, secondary);
    hint_.setJustificationType(juce::Justification::centredLeft);
    for (auto* label : { &startLabel_, &endLabel_, &gainLabel_, &fadeInLabel_, &fadeOutLabel_ }) {
        label->setFont(captionFont());
        label->setColour(juce::Label::textColourId, secondary);
    }
    startLabel_.setText(tr("트림 시작 (초)"), juce::dontSendNotification);
    endLabel_.setText(tr("트림 끝 (초)"), juce::dontSendNotification);
    for (auto* field : { &start_, &end_ }) {
        field->setRange(0, std::numeric_limits<double>::max());
        field->valuePerPixel = 0.01;
        field->fineValuePerPixel = 0.001;
        field->keyStep = 0.01;
        field->format = [](double value) { return juce::String(value, 3); };
    }
    start_.onCommit = [this](double value) { applyEdge(project::ClipEdge::start, value); };
    end_.onCommit = [this](double value) { applyEdge(project::ClipEdge::end, value); };

    gainLabel_.setText(tr("게인 dB"), juce::dontSendNotification);
    fadeInLabel_.setText(tr("페이드 인 ms"), juce::dontSendNotification);
    fadeOutLabel_.setText(tr("페이드 아웃 ms"), juce::dontSendNotification);

    gain_.setRange(-60.0, 6.0);
    gain_.valuePerPixel = 0.25;
    gain_.fineValuePerPixel = 0.01;
    gain_.keyStep = 0.5;
    gain_.format = [](double value) { return (value > 0 ? "+" : "") + juce::String(value, 2); };
    gain_.setTooltip(tr("클립 게인 · 드래그하면 놓을 때 적용됩니다. Shift로 세밀하게, 더블클릭으로 직접 입력합니다."));
    gain_.onCommit = [this](double value) { applyGain(value); };
    for (auto* field : { &fadeIn_, &fadeOut_ }) {
        field->setRange(0.0, 600000.0);
        field->valuePerPixel = 5.0;
        field->fineValuePerPixel = 0.5;
        field->keyStep = 10.0;
        field->format = [](double value) { return juce::String(value, value < 100 ? 1 : 0); };
    }
    fadeIn_.onCommit = [this](double value) { applyEdge(project::ClipEdge::fadeIn, start_.value() + value / 1000.0); };
    fadeOut_.onCommit = [this](double value) { applyEdge(project::ClipEdge::fadeOut, end_.value() - value / 1000.0); };
    fadeIn_.setTooltip(tr("페이드 인 길이(밀리초) · 드래그하거나 더블클릭해 입력합니다."));
    fadeOut_.setTooltip(tr("페이드 아웃 길이(밀리초) · 드래그하거나 더블클릭해 입력합니다."));

    slip_.onClick = [this] { timeline_.editClipSourceOffset(); };
    slip_.setTooltip(tr("타임라인 위치와 길이를 유지하며 읽을 원본 구간을 바꿉니다."));
    normalize_.onClick = [this] { normalizePeak(); };
    normalize_.setTooltip(tr("클립에서 사용한 원본 샘플의 피크를 기준으로 클립 게인을 맞춥니다."));
    warp_.onClick = [this] { editWarpMarker(); };
    warp_.setTooltip(tr("원본 샘플을 곡의 박에 고정하거나 이웃 마커 사이에서 이동합니다."));
    sampleTiming_.onClick = [this] { editSampleAdjustment(); };
    sampleTiming_.setTooltip(tr("원본 BPM을 지정해 곡 템포를 따라가고 반음 단위로 전조합니다."));
    split_.onClick = [this] { timeline_.splitSelected(); };
    erase_.onClick = [this] { timeline_.deleteSelected(); };
    crossfade_.onClick = [this] {
        const auto& selected = timeline_.selectedClips();
        if (selected.size() != 2) return;
        const auto source = controller_.snapshot();
        controller_.applyClipCommands(project::planAudioCrossfade(*source.project, *selected.begin(), *selected.rbegin()), source);
    };
    split_.setTooltip(tr("선택한 클립을 재생 위치에서 둘로 나눕니다."));
    erase_.setTooltip(tr("선택한 클립을 삭제합니다."));
    crossfade_.setTooltip(tr("같은 트랙에서 겹치는 오디오 클립 두 개 사이에 크로스페이드를 만듭니다."));

    chooser_.setTitle(tr("편집할 클립"));
    chooser_.setTextWhenNothingSelected(tr("편집할 클립 선택"));
    chooser_.onChange = [this] {
        const int index = chooser_.getSelectedItemIndex();
        if (index >= 0 && index < static_cast<int>(choices_.size())) timeline_.selectClip(choices_[static_cast<std::size_t>(index)]);
    };
    refresh();
}

void ClipDetail::refresh()
{
    const auto snapshot = controller_.snapshot();
    const auto& project = *snapshot.project;
    const auto& selected = timeline_.selectedClips();
    const auto primary = timeline_.selectedClip();
    const bool editable = !controller_.inputActive() && !controller_.automationRecording() && !controller_.editingLocked();

    const bool linkedAudio = selected.size() > 1 && project.audioClips.contains(primary)
        && selected == project::linkedClips(project, primary);
    Mode mode = Mode::none;
    if (project.midiClips.contains(primary)
        && std::ranges::all_of(selected, [&](const auto& id) { return project.midiClips.contains(id); })) mode = Mode::midi;
    else if (selected.size() > 1 && !linkedAudio) mode = Mode::multiple;
    else if (project.audioClips.contains(primary)) mode = Mode::audio;

    if (mode != Mode::midi && pianoRoll_) {
        pianoRoll_.reset();
        shownMidi_.clear();
        shownMidiGroup_.clear();
    }
    mode_ = mode;
    const bool audio = mode == Mode::audio, multiple = mode == Mode::multiple, none = mode == Mode::none;
    heading_.setVisible(!none && mode != Mode::midi);
    info_.setVisible(audio || multiple);
    for (auto* component : std::initializer_list<juce::Component*> { &startLabel_, &endLabel_, &start_, &end_, &fadeInLabel_, &fadeOutLabel_, &fadeIn_, &fadeOut_, &split_ })
        component->setVisible(audio);
    gainLabel_.setVisible(audio && !linkedAudio);
    gain_.setVisible(audio && !linkedAudio);
    erase_.setVisible(audio || multiple);
    crossfade_.setVisible(multiple);
    sampleTiming_.setVisible(audio && !linkedAudio);
    warp_.setVisible(audio && !linkedAudio);
    normalize_.setVisible(audio && !linkedAudio);
    slip_.setVisible(audio && !linkedAudio);
    hint_.setVisible(none);
    chooser_.setVisible(none);

    if (mode == Mode::midi) {
        showMidi(primary, selected);
        resized();
        return;
    }

    if (none) {
        chooser_.clear(juce::dontSendNotification);
        choices_.clear();
        const auto add = [&](const project::Id& id, const project::Id& track, project::Ticks position) {
            choices_.push_back(id);
            chooser_.addItem(juce::String::fromUTF8(project.tracks.at(track).name.c_str()) + " @ "
                + juce::String(project::secondsAtTicks(project, position), 3) + tr("초"), static_cast<int>(choices_.size()));
        };
        for (const auto& [id, clip] : project.audioClips) add(id, clip.trackId, clip.position);
        for (const auto& [id, clip] : project.midiClips) add(id, clip.trackId, clip.position);
        chooser_.setEnabled(!choices_.empty());
        hint_.setText(choices_.empty() ? tr("오디오를 가져오거나 MIDI 클립을 만들면 여기에서 편집합니다.")
                                       : tr("편곡에서 클립을 클릭하거나 목록에서 고르세요. 클립을 더블클릭하면 MIDI는 피아노롤로 엽니다."),
            juce::dontSendNotification);
        resized();
        repaint();
        return;
    }

    if (multiple) {
        heading_.setText(juce::String(static_cast<int>(selected.size())) + tr("개 클립 선택"), juce::dontSendNotification);
        info_.setText(tr("오른쪽 클릭으로 복사·잘라내기·복제를 고릅니다."), juce::dontSendNotification);
        erase_.setEnabled(editable);
        crossfade_.setEnabled(editable && selected.size() == 2 && std::all_of(selected.begin(), selected.end(),
            [&](const auto& id) { return project.audioClips.contains(id); }));
        colour_ = accent;
        resized();
        repaint();
        return;
    }

    const auto& clip = project.audioClips.at(primary);
    const auto& asset = project.assets.at(clip.assetHash);
    colour_ = trackColourOf(project, clip.trackId);
    auto title = juce::String::fromUTF8(project.tracks.at(clip.trackId).name.c_str());
    if (linkedAudio) title += tr(" · 연결된 클립 ") + juce::String(static_cast<int>(selected.size())) + tr("개");
    heading_.setText(title, juce::dontSendNotification);
    const auto start = project::secondsAtTicks(project, clip.position);
    const auto end = project::audioClipSecondsAtSample(project, clip, clip.playbackLength().value);
    auto info = tr("시작 ") + juce::String(start, 3) + tr("초 · 길이 ") + juce::String(end - start, 3) + tr("초 · ")
        + juce::String(asset.sampleRateHz / 1000.0, 1) + " kHz";
    if (clip.sourceBpm) info += tr(" · 원본 ") + juce::String(*clip.sourceBpm) + " BPM";
    if (clip.transposeSemitones != 0) info += tr(" · 전조 ") + juce::String(clip.transposeSemitones) + tr(" 반음");
    if (!clip.warp.empty()) info += tr(" · Warp 마커 ") + juce::String(static_cast<int>(clip.warp.size() - 2)) + tr("개");
    info_.setText(info, juce::dontSendNotification);
    start_.setValue(start);
    end_.setValue(end);
    gain_.setValue(clip.gainDb);
    fadeIn_.setValue((project::audioClipSecondsAtSample(project, clip, clip.fadeIn.value) - start) * 1000.0);
    const auto fadeOutAt = project::audioClipSecondsAtSample(project, clip, clip.playbackLength().value - clip.fadeOut.value);
    fadeOut_.setValue((end - fadeOutAt) * 1000.0);
    for (auto* component : std::initializer_list<juce::Component*> { &start_, &end_, &gain_, &fadeIn_, &fadeOut_, &split_, &erase_, &sampleTiming_, &warp_ })
        component->setEnabled(editable);
    normalize_.setEnabled(editable && !controller_.busy());
    const auto sourceOffset = project::clipSourceOffset(project, primary);
    slip_.setEnabled(editable && sourceOffset && sourceOffset->maximum > 0);
    resized();
    repaint();
}

void ClipDetail::focusEditor()
{
    if (pianoRoll_) pianoRoll_->grabKeyboardFocus();
    else if (gain_.isShowing() && gain_.isEnabled()) gain_.grabKeyboardFocus();
}

void ClipDetail::showMidi(const project::Id& clip, const std::set<project::Id>& comparison)
{
    if (pianoRoll_ && shownMidi_ == clip && shownMidiGroup_ == comparison) return;

    shownMidi_ = clip;
    shownMidiGroup_ = comparison;
    pianoRoll_ = createPianoRollPanel(controller_, clip, comparison, timeline_.shortcuts());
    addAndMakeVisible(*pianoRoll_);
}

void ClipDetail::applyGain(double value)
{
    const auto primary = timeline_.selectedClip();
    controller_.editClip(project::GainAudioClip { primary, std::round(value * 100.0) / 100.0 }, controller_.snapshot());
}

void ClipDetail::normalizePeak()
{
    const auto source = controller_.snapshot();
    const auto id = timeline_.selectedClip();
    if (!source.project->audioClips.contains(id)) return;

    auto* dialog = new juce::AlertWindow(tr("클립 피크 정규화"),
        tr("원본 샘플의 피크로 클립 게인을 계산합니다. 페이드, 피치, 플러그인 처리 전의 값입니다."),
        juce::MessageBoxIconType::NoIcon, getTopLevelComponent());
    dialog->addTextEditor("target", "-1", tr("목표 피크 (-60~0 dBFS)"));
    auto* input = dialog->getTextEditor("target");
    input->setInputRestrictions(8, "-0123456789.");
    const auto readTarget = [input]() -> std::optional<double> {
        auto value = input->getText();
        if (value.startsWithChar('-')) value = value.substring(1);
        if (!value.containsAnyOf("0123456789") || !value.containsOnly("0123456789.")
            || value.indexOfChar('.') != value.lastIndexOfChar('.')) return {};

        const auto target = input->getText().getDoubleValue();
        if (target < -60.0 || target > 0.0) return {};
        return target;
    };

    const auto apply = tr("정규화");
    dialog->addButton(apply, 1, juce::KeyPress(juce::KeyPress::returnKey));
    dialog->addButton(tr("취소"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    input->onTextChange = [dialog, apply, readTarget] { dialog->getButton(apply)->setEnabled(readTarget().has_value()); };
    dialog->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe = juce::Component::SafePointer(this), id, readTarget](int choice) {
            if (!safe || choice != 1) return;
            if (const auto target = readTarget()) safe->controller_.normalizeAudioClipPeak(id, *target);
        }), true);
}

void ClipDetail::applyEdge(project::ClipEdge edge, double target)
{
    const auto source = controller_.snapshot();
    auto planned = project::editLinkedClipEdge(*source.project, timeline_.selectedClip(), edge, target);
    const auto* apply = std::get_if<project::Apply>(&planned);
    if (!apply || !apply->commands.empty()) controller_.applyClipCommands(std::move(planned), source);
    refresh();
}

void ClipDetail::editSampleAdjustment()
{
    const auto source = controller_.snapshot();
    const auto id = timeline_.selectedClip();
    const auto found = source.project->audioClips.find(id);
    if (found == source.project->audioClips.end()) return;

    const auto& clip = found->second;
    auto* dialog = new juce::AlertWindow(tr("샘플 템포 추종·전조"), {}, juce::MessageBoxIconType::NoIcon, getTopLevelComponent());
    dialog->addTextEditor("bpm", clip.sourceBpm ? juce::String(*clip.sourceBpm) : juce::String(),
        tr("원본 BPM (20~300, 비우면 추종 끄기)"));
    dialog->addTextEditor("transpose", juce::String(clip.transposeSemitones), tr("전조 (-48~48 반음)"));
    dialog->getTextEditor("bpm")->setEnabled(clip.warp.empty());
    if (!clip.warp.empty()) dialog->setMessage(tr("수동 Warp 마커가 곡의 박을 결정합니다. 모든 마커를 해제하면 원본 BPM을 바꿀 수 있습니다."));
    dialog->getTextEditor("bpm")->setInputRestrictions(12, "0123456789.");
    dialog->getTextEditor("transpose")->setInputRestrictions(3, "-0123456789");
    const auto applyLabel = tr("적용");
    dialog->addButton(applyLabel, 1, juce::KeyPress(juce::KeyPress::returnKey));
    dialog->addButton(tr("취소"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    const auto read = [dialog, id]() -> std::optional<project::AdjustAudioSample> {
        project::AdjustAudioSample edit { id, {}, 0 };
        const auto bpm = dialog->getTextEditorContents("bpm");
        if (bpm.isNotEmpty()) {
            if (bpm == "." || bpm.indexOfChar('.') != bpm.lastIndexOfChar('.')) return {};

            edit.sourceBpm = bpm.getDoubleValue();
            if (*edit.sourceBpm < project::minSampleBpm || *edit.sourceBpm > project::maxSampleBpm) return {};
        }

        const auto text = dialog->getTextEditorContents("transpose").toStdString();
        const auto end = text.data() + text.size();
        const auto parsed = std::from_chars(text.data(), end, edit.transposeSemitones);
        if (parsed.ec != std::errc {} || parsed.ptr != end
            || edit.transposeSemitones < -project::maxSampleTranspose || edit.transposeSemitones > project::maxSampleTranspose)
            return {};

        return edit;
    };
    const auto update = [dialog, applyLabel, read] { dialog->getButton(applyLabel)->setEnabled(read().has_value()); };
    dialog->getTextEditor("bpm")->onTextChange = update;
    dialog->getTextEditor("transpose")->onTextChange = update;
    update();
    dialog->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe = juce::Component::SafePointer(this), source, read](int choice) {
            if (!safe || choice != 1) return;

            if (const auto edit = read()) safe->controller_.editClip(*edit, source);
        }), true);
}

void ClipDetail::editWarpMarker()
{
    const auto source = controller_.snapshot();
    const auto id = timeline_.selectedClip();
    const auto found = source.project->audioClips.find(id);
    if (found == source.project->audioClips.end()) return;

    const auto& clip = found->second;
    const auto& model = *source.project;
    const auto& asset = model.assets.at(clip.assetHash);
    const auto firstFrame = clip.sourceOffset.value + (clip.loop ? clip.loop->phase.value : 0);
    const auto lastFrame = clip.sourceOffset.value + clip.sourceLength.value;
    const auto cursor = project::audioClipSampleAtSeconds(model, clip, controller_.positionSeconds());
    const auto localFrame = std::clamp(std::round(cursor), 0.0L, static_cast<long double>(lastFrame - firstFrame));
    const auto initial = firstFrame + static_cast<std::int64_t>(localFrame);
    auto* dialog = new juce::AlertWindow(tr("수동 Warp 마커"),
        tr("양옆 타격을 현재 박에 고정한 뒤 가운데 타격의 대상 박을 바꾸세요. 곡의 첫 4분음표는 1박입니다."),
        juce::MessageBoxIconType::NoIcon, getTopLevelComponent());
    dialog->addTextEditor("frame", juce::String(static_cast<juce::int64>(initial)), tr("원본 샘플 위치 (프레임)"));
    auto* frameField = dialog->getTextEditor("frame");
    frameField->setInputRestrictions(19, "0123456789");
    dialog->addTextEditor("beat", {}, tr("대상 박 (곡 시작 기준, 첫 반복 구간)"));
    auto* beatField = dialog->getTextEditor("beat");
    beatField->setInputRestrictions(20, "0123456789.");

    const auto readFrame = [frameField]() -> std::optional<project::Samples> {
        const auto input = frameField->getText().toStdString();
        std::int64_t value = 0;
        const auto result = std::from_chars(input.data(), input.data() + input.size(), value);
        if (result.ec != std::errc{} || result.ptr != input.data() + input.size()) return {};
        return project::Samples { value };
    };
    const auto readBeat = [beatField, resolution = model.ticksPerQuarter]() -> std::optional<project::Ticks> {
        const auto input = beatField->getText();
        if (input.isEmpty() || !input.containsOnly("0123456789.") || input.indexOfChar('.') != input.lastIndexOfChar('.')) return {};
        const auto ticks = (static_cast<long double>(input.getDoubleValue()) - 1) * resolution;
        if (!std::isfinite(ticks) || ticks < 0 || ticks >= std::numeric_limits<std::int64_t>::max()) return {};
        return project::Ticks { static_cast<std::int64_t>(std::round(ticks)) };
    };
    const auto currentBeat = [readFrame, source, id, firstFrame]() -> std::optional<project::Ticks> {
        const auto frame = readFrame();
        auto firstPass = source.project->audioClips.at(id);
        if (!frame || frame->value > source.project->assets.at(firstPass.assetHash).length.value) return {};

        firstPass.loop.reset();
        firstPass.sourceOffset = { firstFrame };
        const auto time = project::audioClipSecondsAtSample(*source.project, firstPass, frame->value - firstFrame);
        return project::ticksAtSeconds(*source.project, time);
    };
    const auto updateBeat = [currentBeat, beatField, resolution = model.ticksPerQuarter] {
        if (const auto ticks = currentBeat())
            beatField->setText(juce::String(1.0 + static_cast<double>(ticks->value) / resolution, 6), false);
    };
    const auto markerCount = clip.warp.size();
    if (markerCount > 2) {
        juce::StringArray items;
        for (std::size_t index = 1; index + 1 < markerCount; ++index)
            items.add(juce::String(static_cast<juce::int64>(clip.warp[index].source.value)) + tr(" 프레임"));
        dialog->addComboBox("markers", items, tr("기존 마커 선택"));
        auto* list = dialog->getComboBoxComponent("markers");
        list->setSelectedItemIndex(-1, juce::dontSendNotification);
        list->setTextWhenNothingSelected(tr("마커 선택"));
        list->onChange = [list, frameField, updateBeat, source, id] {
            const auto index = list->getSelectedItemIndex();
            if (index < 0) return;
            const auto frame = source.project->audioClips.at(id).warp.at(static_cast<std::size_t>(index) + 1).source.value;
            frameField->setText(juce::String(static_cast<juce::int64>(frame)));
            updateBeat();
        };
    }
    const auto apply = tr("마커 적용"), remove = tr("선택 삭제");
    const auto pin = tr("현재 박 고정");
    dialog->addButton(pin, 4);
    dialog->addButton(apply, 1, juce::KeyPress(juce::KeyPress::returnKey));
    dialog->addButton(remove, 2);
    dialog->addButton(tr("모두 해제"), 3);
    dialog->getButton(tr("모두 해제"))->setEnabled(!clip.warp.empty());
    dialog->addButton(tr("취소"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    const auto update = [dialog, apply, pin, remove, readFrame, readBeat, currentBeat, source, id, length = asset.length] {
        const auto frame = readFrame();
        const auto& anchors = source.project->audioClips.at(id).warp;
        const bool interior = frame && frame->value > 0 && *frame < length;
        dialog->getButton(pin)->setEnabled(interior && currentBeat().has_value());
        dialog->getButton(apply)->setEnabled(interior && readBeat().has_value());
        dialog->getButton(remove)->setEnabled(interior && std::ranges::binary_search(anchors, *frame, {}, &project::WarpAnchor::source));
    };
    frameField->onTextChange = update;
    beatField->onTextChange = update;
    updateBeat();
    update();
    dialog->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe = juce::Component::SafePointer(this), source, id, readFrame, readBeat, currentBeat](int choice) {
            if (!safe || choice == 0) return;
            if (choice == 3) {
                safe->controller_.editClip(project::SetAudioWarpMarkers { id, {} }, source);
                return;
            }
            const auto frame = readFrame();
            if (!frame) return;
            auto target = choice == 4 ? currentBeat() : readBeat();
            if (choice == 2) target.reset();
            else if (!target) return;

            safe->controller_.applyClipCommands(project::planWarpMarker(*source.project, id, *frame, target), source);
        }), true);
}

void ClipDetail::paint(juce::Graphics& g)
{
    g.fillAll(surface);
    if (mode_ == Mode::audio || mode_ == Mode::multiple) {
        g.setColour(colour_);
        g.fillRect(12, 10, 4, 22);
    }
}

void ClipDetail::resized()
{
    if (pianoRoll_) {
        pianoRoll_->setBounds(getLocalBounds());
        return;
    }

    auto area = getLocalBounds().reduced(12, 8);
    auto top = area.removeFromTop(26);
    top.removeFromLeft(10);
    heading_.setBounds(top.removeFromLeft(220));
    info_.setBounds(top);
    area.removeFromTop(8);

    if (mode_ == Mode::none) {
        chooser_.setBounds(area.removeFromTop(controlHeight).removeFromLeft(320));
        area.removeFromTop(8);
        hint_.setBounds(area.removeFromTop(22));
        return;
    }

    auto labels = area.removeFromTop(16);
    auto fields = area.removeFromTop(controlHeight + 4);
    const int count = gain_.isVisible() ? 5 : 4;
    const int width = std::min(126, fields.getWidth() / count);
    for (const auto& [label, field] : { std::pair { &startLabel_, &start_ }, std::pair { &endLabel_, &end_ },
             std::pair { &gainLabel_, &gain_ }, std::pair { &fadeInLabel_, &fadeIn_ }, std::pair { &fadeOutLabel_, &fadeOut_ } }) {
        if (!field->isVisible()) continue;
        label->setBounds(labels.removeFromLeft(width).withTrimmedRight(6));
        field->setBounds(fields.removeFromLeft(width).withTrimmedRight(6));
    }
    area.removeFromTop(12);
    auto actions = area.removeFromTop(controlHeight);
    const std::array buttons { &split_, &crossfade_, &erase_, &sampleTiming_, &warp_, &normalize_, &slip_ };
    auto remaining = static_cast<int>(std::count_if(buttons.begin(), buttons.end(),
        [](const auto* button) { return button->isVisible(); }));
    for (auto* button : buttons) {
        if (!button->isVisible()) continue;
        const int desired = button == &split_ || button == &sampleTiming_ || button == &normalize_ ? 130 : button == &erase_ ? 54 : 94;
        const auto buttonWidth = std::max(0, (actions.getWidth() - (remaining - 1) * 6) / remaining);
        button->setBounds(actions.removeFromLeft(std::min(desired, buttonWidth)));
        actions.removeFromLeft(6);
        --remaining;
    }
}

}
