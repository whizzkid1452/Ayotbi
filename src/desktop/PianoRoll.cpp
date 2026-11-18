#include "PianoRoll.h"
#include <cmath>
#include "WorkspaceColours.h"

namespace ayotbi::desktop {
namespace {
std::int64_t roundedWithin(long double value, std::int64_t minimum, std::int64_t maximum)
{
    if (value <= static_cast<long double>(minimum)) return minimum;
    if (value >= static_cast<long double>(maximum)) return maximum;
    return static_cast<std::int64_t>(std::round(value));
}
}
PianoRoll::PianoRoll(DesktopController& controller) : controller_(controller)
{
    setWantsKeyboardFocus(true); setTitle(juce::String::fromUTF8("피아노롤 노트"));
    setDescription(juce::String::fromUTF8("빈 곳을 두 번 클릭해 노트 생성, 본문 이동, 오른쪽 끝 길이 변경. Shift로 여러 노트를 선택합니다."));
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
    clipId_ = std::move(id); gesture_.reset(); selectNotes({}); refresh();
}
void PianoRoll::refresh()
{
    const auto source = controller_.snapshot();
    if (gesture_ && (gesture_->source.generation != source.generation || gesture_->source.revision != source.revision)) gesture_.reset();
    auto selected = selected_;
    const auto* current = pattern(source);
    for (auto it = selected.begin(); it != selected.end();) {
        if (!current || !current->notes.contains(*it)) it = selected.erase(it); else ++it;
    }
    selectNotes(std::move(selected));
    // An unusually large valid pattern must not overflow JUCE's pixel bounds.
    const double quarters = current ? static_cast<double>(current->length.value) / source.project->ticksPerQuarter : 16;
    pixelsPerQuarter_ = std::min(48.0, 4000000.0 / std::max(1.0, quarters));
    setSize(keyWidth + std::max(1, static_cast<int>(std::ceil(quarters * pixelsPerQuarter_))), rulerHeight + 128 * rowHeight);
    repaint();
}
void PianoRoll::selectNotes(std::set<project::Id> selected)
{
    if (selected_ == selected) return;
    selected_ = std::move(selected); if (onSelection) onSelection(); repaint();
}
juce::Rectangle<float> PianoRoll::bounds(const project::Note& note, int resolution) const
{
    return { static_cast<float>(keyWidth + static_cast<double>(note.position.value) / resolution * pixelsPerQuarter_),
        static_cast<float>(rulerHeight + (127 - note.pitch) * rowHeight + 1),
        static_cast<float>(std::max(2.0, static_cast<double>(note.length.value) / resolution * pixelsPerQuarter_)), static_cast<float>(rowHeight - 2) };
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
    const int last = std::min(127, (visible.getBottom() - rulerHeight) / rowHeight);
    g.setFont(juce::FontOptions(10.0f));
    for (int row = first; row <= last; ++row) {
        const int pitch = 127 - row, y = rulerHeight + row * rowHeight;
        const bool black = juce::MidiMessage::isMidiNoteBlack(pitch);
        g.setColour(juce::Colour(black ? 0xff1b222c : 0xff222c36)); g.fillRect(0, y, getWidth(), rowHeight - 1);
        g.setColour(workspaceColours::secondary);
        if (pitch % 12 == 0 || rowHeight >= 16) g.drawText(juce::MidiMessage::getMidiNoteName(pitch, true, true, 4), 4, y, keyWidth - 8, rowHeight, juce::Justification::centredLeft);
    }
    const double tickWidth = pixelsPerQuarter_ / source.project->ticksPerQuarter;
    const double desired = static_cast<double>(snapStep(*source.project).value) * tickWidth;
    const auto stride = static_cast<std::int64_t>(std::max(1.0, std::ceil(8.0 / std::max(0.000001, desired))));
    const double gridPixels = desired * static_cast<double>(stride);
    if (gridPixels > 0) {
        const auto from = std::max(0, static_cast<int>((visible.getX() - keyWidth) / gridPixels));
        const auto to = static_cast<int>((visible.getRight() - keyWidth) / gridPixels) + 1;
        for (int index = from; index <= to; ++index) {
            const auto pixel = keyWidth + index * gridPixels;
            if (pixel < visible.getX() || pixel > visible.getRight()) continue;
            const int x = static_cast<int>(pixel);
            g.setColour(workspaceColours::separator); g.drawVerticalLine(x, 0, static_cast<float>(getHeight()));
        }
    }
    if (current) for (const auto& [id, stored] : current->notes) {
        const auto& note = gesture_ && gesture_->preview.contains(id) ? gesture_->preview.at(id) : stored;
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
    g.setColour(workspaceColours::secondary); g.setFont(juce::FontOptions(11.0f));
    const double labelStep = std::max(1.0, std::ceil(40 / pixelsPerQuarter_));
    const double labelPixels = labelStep * pixelsPerQuarter_;
    const auto firstLabel = std::max(0.0, std::floor((horizontalOffset - keyWidth) / labelPixels));
    const int count = static_cast<int>(std::ceil(area.getWidth() / labelPixels)) + 2;
    for (int index = 0; index < count; ++index) {
        const auto label = firstLabel + index;
        const int x = keyWidth + static_cast<int>(label * labelPixels) - horizontalOffset + area.getX();
        g.drawVerticalLine(x, static_cast<float>(area.getY()), static_cast<float>(area.getBottom()));
        g.drawText(juce::String(label * labelStep + 1, 0), x + 4, area.getY(), 60, area.getHeight(), juce::Justification::centredLeft);
    }
}
void PianoRoll::mouseDown(const juce::MouseEvent& event)
{
    if (controller_.inputActive() || event.y < rulerHeight || event.x < keyWidth) return;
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
    const auto raw = (event.x - keyWidth) / pixelsPerQuarter_ * source.project->ticksPerQuarter;
    auto tick = roundedWithin(raw, 0, current->length.value - 1);
    const auto step = snapStep(*source.project).value;
    if (step > 0) tick -= tick % step;
    const auto defaultLength = step > 0 ? step : std::max(1, source.project->ticksPerQuarter / 4);
    project::Note note { { tick }, { std::min(defaultLength, current->length.value - tick) },
        juce::jlimit(0, 127, 127 - (event.y - rulerHeight) / rowHeight), 100 };
    const auto id = juce::Uuid().toString().toStdString();
    gesture_.reset();
    if (controller_.editMidi(project::AddMidiNote { clipId_, id, note }, source)) { selectNotes({ id }); refresh(); }
}
void PianoRoll::mouseDrag(const juce::MouseEvent& event)
{
    if (!gesture_) return;
    auto& gesture = *gesture_; const auto* current = pattern(gesture.source); if (!current) return;
    std::int64_t left = -current->length.value, right = current->length.value;
    int lowPitch = -127, highPitch = 127;
    for (const auto& [id, note] : gesture.original) {
        (void)id; left = std::max(left, -note.position.value); right = std::min(right, current->length.value - note.position.value - note.length.value);
        lowPitch = std::max(lowPitch, -note.pitch); highPitch = std::min(highPitch, 127 - note.pitch);
    }
    // Movement limits are shared by the selection, preserving relative spacing.
    const long double raw = (event.position.x - gesture.origin.x) / pixelsPerQuarter_ * gesture.source.project->ticksPerQuarter;
    const auto dragTicks = roundedWithin(raw, left, right);
    const auto delta = std::clamp(project::snapTicks({ dragTicks }, gesture.snapStep).value, left, right);
    const auto pitchDelta = juce::jlimit(lowPitch, highPitch, static_cast<int>(std::round((gesture.origin.y - event.position.y) / rowHeight)));
    gesture.preview = gesture.original;
    for (auto& [id, note] : gesture.preview) {
        (void)id;
        if (gesture.resize) {
            const auto length = static_cast<long double>(note.length.value) + raw;
            const auto available = current->length.value - note.position.value;
            const auto requested = roundedWithin(length, 1, available);
            note.length.value = std::clamp(project::snapTicks({ requested }, gesture.snapStep).value, std::int64_t { 1 }, available);
        } else { note.position.value += delta; note.pitch += pitchDelta; }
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

void PianoRoll::quantizeSelected()
{
    const auto source = controller_.snapshot();
    const auto step = snapStep(*source.project);
    if (step.value > 0 && !selected_.empty())
        controller_.editMidi(project::QuantizeMidiNotes { clipId_, { selected_.begin(), selected_.end() }, step }, source);
    refresh();
}

void PianoRoll::deleteSelected()
{
    if (!selected_.empty()) controller_.editMidi(project::EraseMidiNotes { clipId_, { selected_.begin(), selected_.end() } }, controller_.snapshot());
    refresh();
}
bool PianoRoll::keyPressed(const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey && gesture_) { gesture_.reset(); repaint(); return true; }
    if (key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey) { deleteSelected(); return true; }
    if (key.getModifiers().isCommandDown() && key.getKeyCode() == 'A') { selectAll(); return true; }
    if (key.getModifiers().isCommandDown() && key.getKeyCode() == 'Z') {
        gesture_.reset(); controller_.execute(key.getModifiers().isShiftDown() ? project::EditAction(project::Redo {}) : project::EditAction(project::Undo {})); refresh(); return true;
    }
    return false;
}
}
