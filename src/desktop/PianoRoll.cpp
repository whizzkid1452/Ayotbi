#include "PianoRoll.h"
#include "AccessibleSelection.h"
#include "WorkspaceColours.h"
#include "project/ClipLoop.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>

namespace ayotbi::desktop {
namespace {
std::int64_t roundedWithin(long double value, std::int64_t minimum, std::int64_t maximum)
{
    if (value <= static_cast<long double>(minimum)) return minimum;
    if (value >= static_cast<long double>(maximum)) return maximum;
    return static_cast<std::int64_t>(std::round(value));
}

juce::PropertiesFile::Options groovePreferences()
{
    juce::PropertiesFile::Options options;
    options.applicationName = "MIDI Groove";
    options.folderName = "Ayotbi";
    options.filenameSuffix = ".settings";
    options.osxLibrarySubFolder = "Application Support";
    options.millisecondsBeforeSaving = -1;
    return options;
}

std::optional<project::MidiGroove> readSavedGroove()
{
    const juce::PropertiesFile preferences(groovePreferences());
    const auto offsets = juce::StringArray::fromTokens(preferences.getValue("offsets"), ",", {});
    project::MidiGroove groove {};
    if (offsets.size() != static_cast<int>(groove.size())) return {};

    for (std::size_t i = 0; i < groove.size(); ++i) {
        const auto value = offsets[static_cast<int>(i)].toStdString();
        const auto last = value.data() + value.size();
        const auto parsed = std::from_chars(value.data(), last, groove[i]);
        if (parsed.ec != std::errc {} || parsed.ptr != last
            || groove[i] < -project::maxGrooveOffset || groove[i] > project::maxGrooveOffset) return {};
    }

    return groove;
}

bool saveGroove(const project::MidiGroove& groove)
{
    juce::PropertiesFile preferences(groovePreferences());
    juce::StringArray offsets;
    for (const auto offset : groove) offsets.add(juce::String(offset));

    preferences.setValue("offsets", offsets.joinIntoString(","));
    return preferences.saveIfNeeded();
}

std::optional<project::MidiQuantizeOptions> readQuantizeOptions(juce::AlertWindow& dialog,
    const std::optional<project::MidiGroove>& saved, std::uint32_t seed)
{
    project::MidiQuantizeOptions options;
    options.seed = seed;
    const auto read = [&](const char* id, int minimum, int maximum, int& value) {
        const auto text = dialog.getTextEditorContents(id);
        if (text.isEmpty() || !text.containsOnly("0123456789")) return false;

        value = text.getIntValue();
        return minimum <= value && value <= maximum;
    };
    if (!read("strength", 0, 100, options.strengthPercent) || !read("swing", 50, 75, options.swingPercent)
        || !read("timing", 0, 25, options.timingJitterPercent) || !read("velocity", 0, 24, options.velocityJitter)) return {};

    if (saved && dialog.getComboBoxComponent("groove")->getSelectedItemIndex() == 1) options.groove = saved;
    return options;
}

}

PianoRoll::PianoRoll(DesktopController& controller, const ShortcutSettings& shortcuts)
    : controller_(controller), shortcuts_(shortcuts)
{
    setWantsKeyboardFocus(true);
    setHasFocusOutline(true);
    setTitle(juce::String::fromUTF8("피아노롤 노트"));
    setDescription(juce::String::fromUTF8("좌우 화살표로 노트를 선택하고 위아래 화살표로 음높이를 바꿉니다. Shift와 좌우 화살표로 시간을 옮기고 Escape로 편곡에 돌아갑니다."));
    refresh();
}

const project::Pattern* PianoRoll::pattern(const project::ProjectSnapshot& source) const
{
    const auto clip = source.project->midiClips.find(clipId_);
    if (clip == source.project->midiClips.end()) return nullptr;
    const auto found = source.project->patterns.find(clip->second.patternId);
    return found == source.project->patterns.end() ? nullptr : &found->second;
}
void PianoRoll::setClip(project::Id id)
{
    if (clipId_ == id) return;
    clipId_ = std::move(id);
    gesture_.reset();
    quantizePreview_.reset();
    selectNotes({});
    refresh();
}

void PianoRoll::setComparisonClips(std::set<project::Id> clips)
{
    if (comparisonClips_ == clips) return;

    comparisonClips_ = std::move(clips);
    gesture_.reset();
    refresh();
}

void PianoRoll::setFolded(bool folded)
{
    if (folded_ == folded) return;

    folded_ = folded;
    gesture_.reset();
    refresh();
}

int PianoRoll::pitchAtY(int y) const
{
    return pitchRows_[static_cast<std::size_t>(std::clamp((y - rulerHeight) / rowHeight, 0, rowCount_ - 1))];
}

int PianoRoll::yForPitch(int pitch) const
{
    const auto first = pitchRows_.begin();
    const auto end = first + rowCount_;
    const auto row = std::lower_bound(first, end, pitch, std::greater<int> {});
    return rulerHeight + std::min(static_cast<int>(row - first), rowCount_ - 1) * rowHeight;
}

void PianoRoll::refreshPitches(const project::Project& project, const project::Pattern* active)
{
    std::array<bool, 128> used {};
    if (folded_) {
        if (active)
            for (const auto& entry : active->notes) used[static_cast<std::size_t>(entry.second.pitch)] = true;

        if (comparisonClips_.contains(clipId_)) {
            for (const auto& id : comparisonClips_) {
                if (id == clipId_) continue;

                const auto found = project.midiClips.find(id);
                if (found == project.midiClips.end()) continue;

                const auto& clip = found->second;
                const auto& pattern = project.patterns.at(clip.patternId);
                const auto end = clip.sourceOffset.value + clip.length.value;
                for (const auto& entry : pattern.notes) {
                    const auto& note = entry.second;
                    if (note.position.value < end && clip.sourceOffset.value < note.position.value + note.length.value)
                        used[static_cast<std::size_t>(note.pitch)] = true;
                }
            }
        }
    }

    const bool hasFoldRows = project.musicalKey || std::ranges::any_of(used, [](bool pitchUsed) { return pitchUsed; });
    rowCount_ = 0;
    rowForPitch_.fill(-1);
    for (int pitch = 127; pitch >= 0; --pitch) {
        const auto index = static_cast<std::size_t>(pitch);
        const auto inScale = project.musicalKey && project::scaleContains(*project.musicalKey, pitch);
        if (folded_ && hasFoldRows && !used[index] && !inScale) continue;

        pitchRows_[static_cast<std::size_t>(rowCount_)] = pitch;
        rowForPitch_[index] = rowCount_++;
    }
}

void PianoRoll::refresh()
{
    const auto source = controller_.snapshot();
    if (gesture_ && (gesture_->source.generation != source.generation || gesture_->source.revision != source.revision)) gesture_.reset();
    if (quantizePreview_ && (quantizePreview_->source.generation != source.generation
        || quantizePreview_->source.revision != source.revision)) quantizePreview_.reset();

    auto selected = selected_;
    const auto* current = pattern(source);
    for (auto it = selected.begin(); it != selected.end();) {
        if (!current || !current->notes.contains(*it)) it = selected.erase(it); else ++it;
    }
    selectNotes(std::move(selected));
    updateAccessibleSelection();
    const auto& project = *source.project;
    const auto active = project.midiClips.find(clipId_);
    long double range = current ? current->length.value : static_cast<long double>(project.ticksPerQuarter) * 16;
    viewStart_ = 0;
    activePatternOffset_ = 0;
    if (current && comparisonClips_.size() > 1 && comparisonClips_.contains(clipId_)) {
        const auto& clip = active->second;
        const auto phase = clip.loop ? clip.loop->phase.value : 0;
        const auto origin = static_cast<long double>(clip.position.value) - clip.sourceOffset.value - phase;
        auto viewStart = origin;
        auto viewEnd = origin + range;
        for (const auto& id : comparisonClips_) {
            if (id == clipId_) continue;

            if (const auto found = project.midiClips.find(id); found != project.midiClips.end()) {
                const auto begin = static_cast<long double>(found->second.position.value);
                viewStart = std::min(viewStart, begin);
                viewEnd = std::max(viewEnd, begin + found->second.playbackLength().value);
            }
        }
        viewStart_ = viewStart;
        activePatternOffset_ = origin - viewStart;
        range = viewEnd - viewStart;
    }

    // An unusually large valid pattern must not overflow JUCE's pixel bounds.
    const auto quarters = range / project.ticksPerQuarter;
    pixelsPerQuarter_ = static_cast<double>(std::min(48.0L, 4000000.0L / std::max(1.0L, quarters)));
    refreshPitches(project, current);
    setSize(keyWidth + std::max(1, static_cast<int>(std::ceil(quarters * pixelsPerQuarter_))), rulerHeight + rowCount_ * rowHeight);
    repaint();
}
void PianoRoll::selectNotes(std::set<project::Id> selected)
{
    if (selected_ == selected) return;
    selected_ = std::move(selected);
    updateAccessibleSelection();
    if (onSelection) onSelection();
    repaint();
}
juce::Rectangle<float> PianoRoll::bounds(const project::Note& note, int resolution) const
{
    return noteRectangle(activePatternOffset_ + note.position.value, note.length, note.pitch, resolution);
}

juce::Rectangle<float> PianoRoll::noteRectangle(long double ticks, project::Ticks duration, int pitch, int resolution) const
{
    const auto row = rowForPitch_[static_cast<std::size_t>(pitch)];
    if (row < 0) return {};

    return { static_cast<float>(keyWidth + ticks / resolution * pixelsPerQuarter_),
        static_cast<float>(rulerHeight + row * rowHeight + 1),
        static_cast<float>(std::max(2.0, static_cast<double>(duration.value) / resolution * pixelsPerQuarter_)),
        static_cast<float>(rowHeight - 2) };
}

void PianoRoll::paintComparison(juce::Graphics& g, const project::Project& project, juce::Rectangle<int> visible) const
{
    if (comparisonClips_.size() < 2 || !comparisonClips_.contains(clipId_)) return;

    for (const auto& id : comparisonClips_) {
        if (id == clipId_) continue;

        const auto clip = project.midiClips.find(id);
        if (clip == project.midiClips.end()) continue;

        const auto pattern = project.patterns.find(clip->second.patternId);
        if (pattern == project.patterns.end()) continue;

        const auto& item = clip->second;
        const auto origin = static_cast<long double>(item.position.value) - viewStart_;
        project::visitClipWindows(item.length, item.loop, [&](const project::ClipWindow<project::Ticks>& window) {
            const auto source = item.sourceOffset.value + window.source.value;
            for (const auto& entry : pattern->second.notes) {
                const auto& note = entry.second;
                const auto begin = std::max(note.position.value, source);
                const auto end = std::min(note.position.value + note.length.value, source + window.length.value);
                if (begin >= end) continue;

                const auto area = noteRectangle(origin + window.playback.value + (begin - source), { end - begin },
                    note.pitch, project.ticksPerQuarter);
                if (!area.toNearestInt().intersects(visible)) continue;

                g.setColour(workspaceColours::noteFill.withAlpha(0.18f));
                g.fillRoundedRectangle(area, 2);
                g.setColour(workspaceColours::secondary.withAlpha(0.8f));
                g.drawRoundedRectangle(area, 2, 1);
            }
        });
    }
}

juce::Rectangle<float> PianoRoll::noteBounds(const project::Id& id) const
{
    const auto source = controller_.snapshot(); const auto* current = pattern(source);
    if (!current || !current->notes.contains(id)) return {};
    return bounds(current->notes.at(id), source.project->ticksPerQuarter);
}
void PianoRoll::paint(juce::Graphics& g)
{
    g.fillAll(workspaceColours::background); const auto visible = g.getClipBounds();
    const auto source = controller_.snapshot(); const auto* current = pattern(source);
    const int first = std::max(0, (visible.getY() - rulerHeight) / rowHeight);
    const int last = std::min(rowCount_ - 1, (visible.getBottom() - rulerHeight) / rowHeight);
    const auto& key = source.project->musicalKey;
    g.setFont(workspaceColours::captionFont());
    for (int row = first; row <= last; ++row) {
        const int pitch = pitchRows_[static_cast<std::size_t>(row)], y = rulerHeight + row * rowHeight;
        const bool black = juce::MidiMessage::isMidiNoteBlack(pitch);
        const bool inScale = key && project::scaleContains(*key, pitch);
        const bool root = key && pitch % 12 == key->root;
        auto background = juce::Colour(black ? 0xff1b222c : 0xff222c36);
        if (inScale) background = background.interpolatedWith(workspaceColours::highlightColour, root ? 0.21f : 0.09f);
        g.setColour(background);
        g.fillRect(0, y, getWidth(), rowHeight - 1);
        g.setColour(root ? workspaceColours::highlightColour : workspaceColours::secondary);
        if (pitch % 12 == 0 || rowHeight >= 16) g.drawText(juce::MidiMessage::getMidiNoteName(pitch, true, true, 4), 4, y, keyWidth - 8, rowHeight, juce::Justification::centredLeft);
    }
    const double tickWidth = pixelsPerQuarter_ / source.project->ticksPerQuarter;
    const double desired = static_cast<double>(snapStep(*source.project).value) * tickWidth;
    const auto stride = static_cast<std::int64_t>(std::max(1.0, std::ceil(8.0 / std::max(0.000001, desired))));
    const double gridPixels = desired * static_cast<double>(stride);
    if (gridPixels > 0) {
        const auto gridStart = keyWidth + static_cast<double>(activePatternOffset_) * tickWidth;
        const auto from = std::floor((std::max(keyWidth, visible.getX()) - gridStart) / gridPixels);
        const auto to = std::ceil((visible.getRight() - gridStart) / gridPixels);
        for (auto index = from; index <= to; ++index) {
            const auto pixel = gridStart + index * gridPixels;
            if (pixel < std::max(keyWidth, visible.getX()) || pixel > visible.getRight()) continue;
            const int x = static_cast<int>(pixel);
            g.setColour(workspaceColours::separator); g.drawVerticalLine(x, 0, static_cast<float>(getHeight()));
        }
    }
    paintComparison(g, *source.project, visible);
    if (current) for (const auto& [id, stored] : current->notes) {
        const auto& note = gesture_ && gesture_->preview.contains(id) ? gesture_->preview.at(id)
            : quantizePreview_ && quantizePreview_->notes.contains(id) ? quantizePreview_->notes.at(id) : stored;
        const auto area = bounds(note, source.project->ticksPerQuarter);
        if (!area.toNearestInt().intersects(visible)) continue;
        const bool selected = selected_.contains(id);
        g.setColour(workspaceColours::noteFill.withAlpha(0.35f + 0.65f * note.velocity / 127)); g.fillRoundedRectangle(area, 2);
        g.setColour(selected ? workspaceColours::highlightColour : workspaceColours::noteFill.darker(0.6f)); g.drawRoundedRectangle(area, 2, selected ? 2.0f : 1.0f);
    }
}
void PianoRoll::paintRuler(juce::Graphics& g, juce::Rectangle<int> area, int horizontalOffset) const
{
    juce::Graphics::ScopedSaveState scoped(g); g.reduceClipRegion(area);
    g.setColour(workspaceColours::raised); g.fillRect(area);
    g.setColour(workspaceColours::secondary);
    g.setFont(workspaceColours::captionFont());
    const double labelStep = std::max(1.0, std::ceil(40 / pixelsPerQuarter_));
    const double labelPixels = labelStep * pixelsPerQuarter_;
    const auto rulerOrigin = keyWidth + static_cast<double>(activePatternOffset_) * pixelsPerQuarter_
        / controller_.snapshot().project->ticksPerQuarter;
    const auto firstLabel = std::max(0.0, std::floor((horizontalOffset - rulerOrigin) / labelPixels));
    const int count = static_cast<int>(std::ceil(area.getWidth() / labelPixels)) + 2;
    for (int index = 0; index < count; ++index) {
        const auto label = firstLabel + index;
        const int x = static_cast<int>(rulerOrigin + label * labelPixels) - horizontalOffset + area.getX();
        g.drawVerticalLine(x, static_cast<float>(area.getY()), static_cast<float>(area.getBottom()));
        g.drawText(juce::String(label * labelStep + 1, 0), x + 4, area.getY(), 60, area.getHeight(), juce::Justification::centredLeft);
    }
}
void PianoRoll::insertStepChord(std::span<const MidiStepNote> chord)
{
    if (chord.empty() || !stepInput_ || controller_.playing() || controller_.busy()
        || controller_.inputActive() || controller_.automationRecording() || controller_.editingLocked())
        return;

    const auto source = controller_.snapshot();
    const auto& project = *source.project;
    const auto found = project.midiClips.find(clipId_);
    if (found == project.midiClips.end()) return;

    const auto at = project::ticksAtSeconds(project, controller_.positionSeconds());
    const auto& clip = found->second;
    if (!at || *at < clip.position) return;

    const auto offset = at->value - clip.position.value;
    if (offset >= clip.playbackLength().value) return;

    const auto phase = clip.loop ? project::sliceClipLoop(clip.length, *clip.loop, { offset }, { 1 }).phase.value : offset;
    const auto available = std::min(clip.length.value - phase, clip.playbackLength().value - offset);
    const auto step = snapStep(project).value;
    const auto length = std::min(available, step > 0 ? step : std::max(1, project.ticksPerQuarter / 4));
    project::AddMidiNotes edit { clipId_, {} };
    std::set<project::Id> selected;
    for (const auto& played : chord) {
        const auto id = juce::Uuid().toString().toStdString();
        edit.notes.emplace(id, project::Note { { clip.sourceOffset.value + phase }, { length }, played.pitch, played.velocity });
        selected.insert(id);
    }
    if (!controller_.editMidi(std::move(edit), source)) return;

    const auto advance = std::min(length, std::numeric_limits<std::int64_t>::max() - at->value);
    controller_.seek(project::secondsAtTicks(project, { at->value + advance }));
    selectNotes(std::move(selected));
    refresh();
}

void PianoRoll::mouseDown(const juce::MouseEvent& event)
{
    if (controller_.inputActive() || event.y < rulerHeight) return;
    if (event.x < keyWidth) {
        if (stepInput_ && event.mods.isLeftButtonDown()) {
            const std::array chord { MidiStepNote { pitchAtY(event.y), 100 } };
            insertStepChord(chord);
        }
        return;
    }

    grabKeyboardFocus(); const auto source = controller_.snapshot(); const auto* current = pattern(source);
    if (!current) return;
    project::Id hit;
    for (const auto& [id, note] : current->notes) if (bounds(note, source.project->ticksPerQuarter).contains(event.position)) hit = id;
    if (hit.empty()) { if (!event.mods.isShiftDown()) selectNotes({}); return; }
    auto selected = selected_;
    if (event.mods.isShiftDown()) { if (selected.contains(hit)) selected.erase(hit); else selected.insert(hit); }
    else if (!selected.contains(hit)) selected = { hit };
    selectNotes(std::move(selected)); if (!selected_.contains(hit)) return;
    const bool resize = event.position.x >= bounds(current->notes.at(hit), source.project->ticksPerQuarter).getRight() - 6;
    if (resize) selectNotes({ hit });
    Gesture gesture { source, {}, {}, event.position, resize, snapStep(*source.project) };
    for (const auto& id : selected_) gesture.original.emplace(id, current->notes.at(id));
    gesture.preview = gesture.original; gesture_ = std::move(gesture);
}
void PianoRoll::mouseDoubleClick(const juce::MouseEvent& event)
{
    if (controller_.inputActive() || event.y < rulerHeight || event.x < keyWidth) return;
    const auto source = controller_.snapshot(); const auto* current = pattern(source);
    if (!current) return;
    for (const auto& [id, note] : current->notes) { (void)id; if (bounds(note, source.project->ticksPerQuarter).contains(event.position)) return; }
    const auto raw = (event.x - keyWidth) / pixelsPerQuarter_ * source.project->ticksPerQuarter - activePatternOffset_;
    if (raw < 0.0L || raw >= static_cast<long double>(current->length.value)) return;

    auto tick = roundedWithin(raw, 0, current->length.value - 1);
    const auto step = snapStep(*source.project).value;
    if (step > 0) tick -= tick % step;
    const auto defaultLength = step > 0 ? step : std::max(1, source.project->ticksPerQuarter / 4);
    project::Note note { { tick }, { std::min(defaultLength, current->length.value - tick) },
        pitchAtY(event.y), 100 };
    const auto id = juce::Uuid().toString().toStdString();
    gesture_.reset();
    if (controller_.editMidi(project::AddMidiNote { clipId_, id, note }, source)) { selectNotes({ id }); refresh(); }
}
void PianoRoll::mouseDrag(const juce::MouseEvent& event)
{
    if (!gesture_) return;
    auto& gesture = *gesture_; const auto* current = pattern(gesture.source); if (!current) return;
    std::int64_t left = -current->length.value, right = current->length.value;
    int firstRowDelta = 1 - rowCount_, lastRowDelta = rowCount_ - 1;
    for (const auto& entry : gesture.original) {
        const auto& note = entry.second;
        left = std::max(left, -note.position.value);
        right = std::min(right, current->length.value - note.position.value - note.length.value);
        const auto row = rowForPitch_[static_cast<std::size_t>(note.pitch)];
        firstRowDelta = std::max(firstRowDelta, -row);
        lastRowDelta = std::min(lastRowDelta, rowCount_ - 1 - row);
    }

    // Movement limits preserve timing distances and visible row spacing.
    const long double raw = (event.position.x - gesture.origin.x) / pixelsPerQuarter_ * gesture.source.project->ticksPerQuarter;
    const auto dragTicks = roundedWithin(raw, left, right);
    const auto delta = std::clamp(project::snapTicks({ dragTicks }, gesture.snapStep).value, left, right);
    const auto rowDelta = static_cast<int>(roundedWithin((event.position.y - gesture.origin.y) / rowHeight, firstRowDelta, lastRowDelta));
    gesture.preview = gesture.original;
    for (auto& [id, note] : gesture.preview) {
        (void)id;
        if (gesture.resize) {
            const auto length = static_cast<long double>(note.length.value) + raw;
            const auto available = current->length.value - note.position.value;
            const auto requested = roundedWithin(length, 1, available);
            note.length.value = std::clamp(project::snapTicks({ requested }, gesture.snapStep).value, std::int64_t { 1 }, available);
        } else {
            note.position.value += delta;
            const auto row = rowForPitch_[static_cast<std::size_t>(note.pitch)] + rowDelta;
            note.pitch = pitchRows_[static_cast<std::size_t>(row)];
        }
    }
    repaint();
}
void PianoRoll::mouseUp(const juce::MouseEvent&)
{
    if (!gesture_) return;
    auto gesture = std::move(*gesture_); gesture_.reset();
    if (gesture.preview != gesture.original) controller_.editMidi(project::ReplaceMidiNotes { clipId_, gesture.preview }, gesture.source);
    refresh();
}
void PianoRoll::selectAll()
{
    const auto source = controller_.snapshot(); const auto* current = pattern(source); std::set<project::Id> ids;
    if (current) for (const auto& [id, note] : current->notes) { (void)note; ids.insert(id); }
    selectNotes(std::move(ids));
}

project::Ticks PianoRoll::snapStep(const project::Project& model) const
{
    auto division = controller_.gridDivision();
    if (division == project::GridDivision::adaptive)
        division = project::adaptiveGridDivision(model, pixelsPerQuarter_);

    return project::gridStep(model, division).value_or(project::Ticks {});
}

void PianoRoll::showQuantizeOptions()
{
    const auto source = controller_.snapshot();
    const auto step = snapStep(*source.project);
    if (!pattern(source) || selected_.empty() || step.value <= 0) return;

    const auto safe = juce::Component::SafePointer(this);
    const auto clip = clipId_;
    const auto selected = selected_;
    const auto saved = readSavedGroove();
    const auto seed = static_cast<std::uint32_t>(juce::Random::getSystemRandom().nextInt());
    auto* dialog = new juce::AlertWindow(juce::String::fromUTF8("선택 노트 퀀타이즈"),
        juce::String::fromUTF8("설정을 바꾸면 선택 노트의 결과를 미리 볼 수 있습니다."),
        juce::MessageBoxIconType::NoIcon, getTopLevelComponent());
    dialog->addTextEditor("strength", "100", juce::String::fromUTF8("강도 0~100%"));
    dialog->addTextEditor("swing", "50", juce::String::fromUTF8("스윙 50~75%"));
    dialog->addTextEditor("timing", "0", juce::String::fromUTF8("타이밍 휴머나이즈 0~25%"));
    dialog->addTextEditor("velocity", "0", juce::String::fromUTF8("벨로시티 휴머나이즈 0~24"));
    if (saved) dialog->addComboBox("groove", { juce::String::fromUTF8("사용 안 함"),
        juce::String::fromUTF8("저장한 그루브") }, juce::String::fromUTF8("그루브"));

    const auto updatePreview = [safe, dialog, source, clip, selected, step, seed, saved] {
        if (!safe || safe->clipId_ != clip) return;

        const auto options = readQuantizeOptions(*dialog, saved, seed);
        if (auto* apply = dialog->getButton(juce::String::fromUTF8("적용"))) apply->setEnabled(options.has_value());
        safe->quantizePreview_.reset();
        if (options) {
            const auto planned = project::planMidiEdit(*source.project,
                project::QuantizeMidiNotes { clip, { selected.begin(), selected.end() }, step, *options });
            if (const auto* commands = std::get_if<project::Apply>(&planned)) {
                const auto& notes = std::get<project::Put<project::Pattern>>(commands->commands.front()).value.notes;
                QuantizePreview preview { source, {} };
                for (const auto& id : selected) preview.notes.emplace(id, notes.at(id));
                safe->quantizePreview_ = std::move(preview);
            }
        }
        safe->refresh();
    };

    for (const auto* field : { "strength", "swing", "timing", "velocity" }) {
        auto* input = dialog->getTextEditor(field);
        input->setInputRestrictions(3, "0123456789");
        input->onTextChange = updatePreview;
    }
    if (saved) dialog->getComboBoxComponent("groove")->onChange = updatePreview;

    dialog->addButton(juce::String::fromUTF8("적용"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    dialog->addButton(juce::String::fromUTF8("선택에서 그루브 저장"), 2);
    dialog->addButton(juce::String::fromUTF8("취소"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    dialog->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe, dialog, source, clip, selected, step, seed, saved](int choice) {
            if (!safe) return;

            safe->quantizePreview_.reset();
            safe->refresh();
            const auto latest = safe->controller_.snapshot();
            if (latest.generation != source.generation || latest.revision != source.revision || safe->clipId_ != clip) return;
            if (choice == 1) {
                if (const auto options = readQuantizeOptions(*dialog, saved, seed))
                    safe->controller_.editMidi(project::QuantizeMidiNotes { clip, { selected.begin(), selected.end() }, step, *options }, source);
            } else if (choice == 2) {
                const auto groove = project::extractMidiGroove(*safe->pattern(source), selected, step);
                const bool stored = groove && saveGroove(*groove);
                juce::AlertWindow::showMessageBoxAsync(stored ? juce::MessageBoxIconType::InfoIcon : juce::MessageBoxIconType::WarningIcon,
                    juce::String::fromUTF8("MIDI 그루브"),
                    juce::String::fromUTF8(stored ? "선택에서 그루브를 저장했습니다." : "그루브를 저장할 수 없습니다."));
            }
            safe->refresh();
        }), true);
    updatePreview();
}

void PianoRoll::deleteSelected()
{
    if (!selected_.empty()) controller_.editMidi(project::EraseMidiNotes { clipId_, { selected_.begin(), selected_.end() } }, controller_.snapshot());
    refresh();
}

void PianoRoll::navigateNote(int direction)
{
    const auto source = controller_.snapshot();
    const auto* current = pattern(source);
    if (!current || current->notes.empty()) return;

    using OrderedNote = std::tuple<project::Ticks, int, project::Id>;
    std::vector<OrderedNote> notes;
    for (const auto& [id, note] : current->notes) notes.emplace_back(note.position, note.pitch, id);
    std::ranges::sort(notes);
    const auto active = std::ranges::find_if(notes, [&](const auto& note) { return selected_.contains(std::get<2>(note)); });
    const auto last = static_cast<std::ptrdiff_t>(notes.size() - 1);
    const auto index = active == notes.end() ? (direction > 0 ? 0 : last)
        : std::clamp<std::ptrdiff_t>(active - notes.begin() + direction, 0, last);
    selectNotes({ std::get<2>(notes[static_cast<std::size_t>(index)]) });
    updateAccessibleSelection(true);
}

void PianoRoll::nudgeNotes(int timeDirection, int pitchDirection)
{
    const auto source = controller_.snapshot();
    const auto* current = pattern(source);
    if (!current || selected_.empty() || controller_.inputActive() || controller_.editingLocked() || controller_.automationRecording()) return;

    auto delta = timeDirection * std::max<std::int64_t>(1, snapStep(*source.project).value);
    std::map<project::Id, project::Note> updated;
    for (const auto& id : selected_) {
        const auto it = current->notes.find(id);
        if (it == current->notes.end()) return;
        const auto& note = it->second;
        delta = std::clamp(delta, -note.position.value, current->length.value - note.position.value - note.length.value);
        pitchDirection = std::clamp(pitchDirection, -note.pitch, 127 - note.pitch);
        updated.emplace(id, note);
    }
    if (delta == 0 && pitchDirection == 0) return;

    for (auto& [id, note] : updated) {
        (void)id;
        note.position.value += delta;
        note.pitch += pitchDirection;
    }
    if (controller_.editMidi(project::ReplaceMidiNotes { clipId_, std::move(updated) }, source)) {
        refresh();
        updateAccessibleSelection(true);
    }
}

void PianoRoll::updateAccessibleSelection(bool announce)
{
    const auto source = controller_.snapshot();
    const auto* current = pattern(source);
    if (!current || selected_.empty()) {
        updateAccessibleTitle(*this, juce::String::fromUTF8("피아노롤 노트"));
        return;
    }
    const auto& id = *selected_.begin();
    const auto found = current->notes.find(id);
    if (found == current->notes.end()) return;

    const auto& note = found->second;
    auto title = juce::MidiMessage::getMidiNoteName(note.pitch, true, true, 4) + juce::String::fromUTF8(" · ")
        + juce::String(1.0 + static_cast<double>(note.position.value) / source.project->ticksPerQuarter, 3) + juce::String::fromUTF8("박");
    if (selected_.size() > 1) title += juce::String::fromUTF8(" · 선택 ") + juce::String(static_cast<int>(selected_.size()));
    updateAccessibleTitle(*this, juce::String::fromUTF8("피아노롤 · ") + title);
    if (!announce) return;

    juce::AccessibilityHandler::postAnnouncement(title, juce::AccessibilityHandler::AnnouncementPriority::medium);
    if (auto* viewport = findParentComponentOfClass<juce::Viewport>()) {
        const auto area = noteBounds(id).getSmallestIntegerContainer();
        if (!area.isEmpty() && !viewport->getViewArea().contains(area.getTopLeft())) viewport->setViewPosition(area.getX(), area.getY());
    }
}

bool PianoRoll::keyPressed(const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey && gesture_) {
        gesture_.reset();
        repaint();
        return true;
    }

    using Action = ShortcutAction;
    const auto action = shortcuts_.actionFor(key, ShortcutContext::pianoRoll);
    if (action) {
        switch (*action) {
            case Action::previousItem: navigateNote(-1); return true;
            case Action::nextItem: navigateNote(1); return true;
            case Action::nudgeLeft: nudgeNotes(-1, 0); return true;
            case Action::nudgeRight: nudgeNotes(1, 0); return true;
            case Action::transposeUp: nudgeNotes(0, 1); return true;
            case Action::transposeDown: nudgeNotes(0, -1); return true;
            case Action::octaveUp: nudgeNotes(0, 12); return true;
            case Action::octaveDown: nudgeNotes(0, -12); return true;
            case Action::deleteSelection: deleteSelected(); return true;
            case Action::selectAll: selectAll(); return true;
            case Action::deselectAll: selectNotes({}); return true;
            case Action::invertSelection: {
                const auto source = controller_.snapshot();
                std::set<project::Id> inverted;
                if (const auto* current = pattern(source)) {
                    for (const auto& [id, note] : current->notes)
                        if (!selected_.contains(id)) inverted.insert(id);
                }
                selectNotes(std::move(inverted));
                return true;
            }
            case Action::quantize: {
                const auto source = controller_.snapshot();
                const auto step = snapStep(*source.project);
                if (!selected_.empty() && step.value > 0) {
                    controller_.editMidi(project::QuantizeMidiNotes { clipId_, { selected_.begin(), selected_.end() }, step, {} }, source);
                    refresh();
                }
                return true;
            }
            default: break;
        }
    }

    const auto history = shortcuts_.actionFor(key);
    if (history != Action::undo && history != Action::redo) return false;

    gesture_.reset();
    controller_.execute(history == Action::redo ? project::EditAction(project::Redo {}) : project::EditAction(project::Undo {}));
    refresh();
    return true;
}
}
