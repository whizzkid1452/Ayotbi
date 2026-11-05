#include "Timeline.h"

#include <cmath>

namespace ayotbi::desktop {
namespace {
const juce::Colour background { 0xff141920 }, grid { 0xff29323d }, text { 0xffdce4ec };
const juce::Colour colours[] { juce::Colour(0xff5dd6c5), juce::Colour(0xffa99aff), juce::Colour(0xffe8b879), juce::Colour(0xff7ba9ed) };
}

Timeline::Timeline(DesktopController& controller) : controller_(controller)
{
    formats_.registerBasicFormats();
    setMouseCursor(juce::MouseCursor::CrosshairCursor);
    setWantsKeyboardFocus(true);
    setAccessible(true);
    setTitle(juce::String::fromUTF8("오디오·미디 타임라인"));
    setDescription(juce::String::fromUTF8("클릭한 위치로 재생 위치를 이동합니다."));
}

Timeline::~Timeline()
{
    for (auto& [hash, thumbnail] : thumbnails_) { (void)hash; thumbnail->removeChangeListener(this); }
}

void Timeline::refresh(int minimumWidth, int minimumHeight)
{
    const auto snapshot = controller_.snapshot();
    if (gesture_ && (gesture_->source.generation != snapshot.generation || gesture_->source.revision != snapshot.revision)) gesture_.reset();
    if (!snapshot.project->audioClips.contains(selected_)) selectClip({});
    if (generation_ != snapshot.generation) {
        for (auto& [hash, thumbnail] : thumbnails_) { (void)hash; thumbnail->removeChangeListener(this); }
        thumbnails_.clear();
        generation_ = snapshot.generation;
    }
    const auto& project = *snapshot.project;
    double duration = 16;
    for (const auto& [id, clip] : project.audioClips) {
        (void)id;
        const auto& asset = project.assets.at(clip.assetHash);
        duration = std::max(duration, project::secondsAtTicks(project, clip.position)
            + static_cast<double>(clip.sourceLength.value) / asset.sampleRateHz + 4);
    }
    for (const auto& [id, clip] : project.midiClips) {
        (void)id;
        duration = std::max(duration, project::secondsAtTicks(project, { clip.position.value + clip.length.value }) + 4);
    }
    setSize(std::max(minimumWidth, headerWidth + static_cast<int>(duration * pixelsPerSecond_)),
        std::max(minimumHeight, rulerHeight + static_cast<int>(project.trackOrder.size()) * trackHeight));
    repaint();
}

void Timeline::setZoom(double pixelsPerSecond) { pixelsPerSecond_ = juce::jlimit(24.0, 240.0, pixelsPerSecond); }

juce::Rectangle<int> Timeline::clipBounds(const project::Project& project, const project::AudioClip& clip) const
{
    const auto track = std::find(project.trackOrder.begin(), project.trackOrder.end(), clip.trackId);
    if (track == project.trackOrder.end()) return {};
    const auto row = static_cast<int>(std::distance(project.trackOrder.begin(), track));
    const auto& asset = project.assets.at(clip.assetHash);
    return { headerWidth + static_cast<int>(project::secondsAtTicks(project, clip.position) * pixelsPerSecond_),
        rulerHeight + row * trackHeight + 12,
        std::max(2, static_cast<int>(static_cast<double>(clip.sourceLength.value) / asset.sampleRateHz * pixelsPerSecond_)), trackHeight - 24 };
}

void Timeline::selectClip(project::Id id)
{
    if (selected_ == id) return;
    selected_ = std::move(id);
    if (onSelection) onSelection();
    repaint();
}

juce::AudioThumbnail& Timeline::thumbnail(const std::string& hash)
{
    auto& thumbnail = thumbnails_[hash];
    if (!thumbnail) {
        thumbnail = std::make_unique<juce::AudioThumbnail>(512, formats_, cache_);
        thumbnail->addChangeListener(this);
        thumbnail->setSource(new juce::FileInputSource(controller_.audioFile(hash)));
    }
    return *thumbnail;
}

void Timeline::paint(juce::Graphics& g)
{
    g.fillAll(background);
    const auto& project = *controller_.snapshot().project;
    const auto visible = g.getClipBounds();
    g.setColour(juce::Colour(0xff1c232c));
    g.fillRect(0, 0, headerWidth, getHeight());
    g.fillRect(0, 0, getWidth(), rulerHeight);
    g.setFont(juce::FontOptions(12.0f));
    g.setColour(juce::Colour(0xff94a2b3));
    g.drawText(juce::String::fromUTF8("트랙 / 원본 샘플레이트"), 20, 0, headerWidth - 28, rulerHeight, juce::Justification::centredLeft);
    const double secondsPerBar = 240.0 / project.tempoMap.front().bpm;
    const int firstBar = std::max(0, static_cast<int>((visible.getX() - headerWidth) / pixelsPerSecond_ / secondsPerBar));
    const int lastBar = static_cast<int>((visible.getRight() - headerWidth) / pixelsPerSecond_ / secondsPerBar) + 1;
    for (int bar = firstBar; bar <= lastBar; ++bar) {
        const int x = headerWidth + static_cast<int>(bar * secondsPerBar * pixelsPerSecond_);
        g.setColour(grid); g.drawVerticalLine(x, 0, static_cast<float>(getHeight()));
        g.setColour(juce::Colour(0xff9baabd));
        g.drawText(juce::String(bar + 1), x + 8, 0, 80, rulerHeight, juce::Justification::centredLeft);
    }
    for (std::size_t index = 0; index < project.trackOrder.size(); ++index) {
        const int y = rulerHeight + static_cast<int>(index) * trackHeight;
        if (y + trackHeight < visible.getY() || y > visible.getBottom()) continue;
        const auto& trackId = project.trackOrder[index];
        const auto& track = project.tracks.at(trackId);
        const auto colour = colours[index % std::size(colours)];
        g.setColour(grid); g.drawHorizontalLine(y + trackHeight, 0, static_cast<float>(getWidth()));
        g.setColour(colour); g.fillRoundedRectangle(12.0f, static_cast<float>(y + 22), 3.0f, 56.0f, 1.5f);
        g.setColour(text); g.setFont(juce::FontOptions(14.0f, juce::Font::bold));
        g.drawFittedText(juce::String(track.name), 25, y + 23, headerWidth - 40, 22, juce::Justification::centredLeft, 1);
        g.setFont(juce::FontOptions(11.0f)); g.setColour(juce::Colour(0xff8797a9));
        juce::String kind = "AUDIO";
        if (track.kind == project::TrackKind::midi) kind = "MIDI";
        if (track.kind == project::TrackKind::bus) kind = "BUS";
        g.drawText(juce::String(static_cast<int>(index + 1)).paddedLeft('0', 2) + "  /  " + kind, 25, y + 53, 170, 20, juce::Justification::centredLeft);
        for (const auto& [id, clip] : project.midiClips) {
            (void)id;
            if (clip.trackId != trackId) continue;
            const double start = project::secondsAtTicks(project, clip.position);
            const double end = project::secondsAtTicks(project, { clip.position.value + clip.length.value });
            const juce::Rectangle<int> bounds { headerWidth + static_cast<int>(start * pixelsPerSecond_), y + 12,
                std::max(2, static_cast<int>((end - start) * pixelsPerSecond_)), trackHeight - 24 };
            if (!bounds.intersects(visible)) continue;
            juce::Graphics::ScopedSaveState scoped(g); g.reduceClipRegion(bounds);
            g.setColour(colour.withAlpha(0.16f)); g.fillRoundedRectangle(bounds.toFloat(), 5);
            g.setColour(colour); g.drawRoundedRectangle(bounds.toFloat().reduced(1), 5, 1);
            g.drawText(juce::String::fromUTF8("MIDI · ") + juce::String(static_cast<int>(project.patterns.at(clip.patternId).notes.size())) + juce::String::fromUTF8(" 노트"), bounds.reduced(10, 2).removeFromTop(22), juce::Justification::centredLeft);
            for (const auto& [noteId, note] : project.patterns.at(clip.patternId).notes) {
                (void)noteId;
                const auto begin = std::max(note.position.value, clip.sourceOffset.value);
                const auto finish = std::min(note.position.value + note.length.value, clip.sourceOffset.value + clip.length.value);
                if (begin >= finish) continue;
                const auto left = project::secondsAtTicks(project, { clip.position.value + begin - clip.sourceOffset.value });
                const auto right = project::secondsAtTicks(project, { clip.position.value + finish - clip.sourceOffset.value });
                g.fillRect(headerWidth + static_cast<int>(left * pixelsPerSecond_), bounds.getBottom() - 8 - note.pitch * 34 / 127,
                    std::max(2, static_cast<int>((right - left) * pixelsPerSecond_)), 3);
            }
        }
        for (const auto& [id, stored] : project.audioClips) {
            const auto& clip = gesture_ && gesture_->clipId == id ? gesture_->preview : stored;
            if (clip.trackId != trackId) continue;
            const auto& asset = project.assets.at(clip.assetHash);
            const double length = static_cast<double>(clip.sourceLength.value) / asset.sampleRateHz;
            const auto bounds = clipBounds(project, clip);
            if (!bounds.intersects(visible)) continue;
            g.setColour(colour.withAlpha(0.16f)); g.fillRoundedRectangle(bounds.toFloat(), 5);
            g.setColour(id == selected_ ? colour : colour.withAlpha(0.65f));
            g.drawRoundedRectangle(bounds.toFloat().reduced(1.0f), 5, id == selected_ ? 2.0f : 1.0f);
            g.setColour(colour); g.setFont(juce::FontOptions(11.0f, juce::Font::bold));
            g.drawText(juce::String(track.name), bounds.reduced(10, 2).removeFromTop(22), juce::Justification::centredLeft);
            auto wave = bounds.reduced(3).withTrimmedTop(24);
            const auto drawn = wave.getIntersection(visible);
            if (!drawn.isEmpty()) {
                const double offset = static_cast<double>(clip.sourceOffset.value) / asset.sampleRateHz;
                const double from = offset + length * (drawn.getX() - wave.getX()) / wave.getWidth();
                const double to = offset + length * (drawn.getRight() - wave.getX()) / wave.getWidth();
                thumbnail(clip.assetHash).drawChannels(g, drawn, from, to, 1.0f);
            }
            const float fadeIn = static_cast<float>(static_cast<double>(clip.fadeIn.value) / asset.sampleRateHz * pixelsPerSecond_);
            const float fadeOut = static_cast<float>(static_cast<double>(clip.fadeOut.value) / asset.sampleRateHz * pixelsPerSecond_);
            g.setColour(colour.withAlpha(0.75f));
            if (fadeIn > 0) g.drawLine(static_cast<float>(bounds.getX()), static_cast<float>(bounds.getBottom()),
                static_cast<float>(bounds.getX()) + fadeIn, static_cast<float>(bounds.getY()), 1.5f);
            if (fadeOut > 0) g.drawLine(static_cast<float>(bounds.getRight()) - fadeOut, static_cast<float>(bounds.getY()),
                static_cast<float>(bounds.getRight()), static_cast<float>(bounds.getBottom()), 1.5f);
            if (id == selected_) {
                g.fillRect(bounds.getX() + 3, bounds.getCentreY() - 10, 2, 20);
                g.fillRect(bounds.getRight() - 5, bounds.getCentreY() - 10, 2, 20);
            }
        }
    }
    if (project.trackOrder.empty()) {
        auto area = getLocalBounds().withTrimmedLeft(headerWidth).withTrimmedTop(rulerHeight).reduced(40);
        g.setColour(text); g.setFont(juce::FontOptions(22.0f));
        g.drawText(juce::String::fromUTF8("첫 오디오 트랙을 만들어보세요"), area.removeFromTop(60), juce::Justification::centred);
        g.setColour(juce::Colour(0xff8797a9)); g.setFont(juce::FontOptions(14.0f));
        g.drawText(juce::String::fromUTF8("파일을 끌어오거나 ‘오디오 가져오기’를 누르세요"), area.removeFromTop(30), juce::Justification::centred);
    }
    const int playhead = headerWidth + static_cast<int>(controller_.positionSeconds() * pixelsPerSecond_);
    g.setColour(juce::Colour(0xfff2c66d)); g.drawVerticalLine(playhead, 0, static_cast<float>(getHeight()));
    g.fillEllipse(static_cast<float>(playhead - 4), 8, 8, 8);
}

void Timeline::mouseDoubleClick(const juce::MouseEvent& event)
{
    if (controller_.inputActive() || !onMidiEdit) return;
    const auto source = controller_.snapshot();
    for (const auto& [id, clip] : source.project->midiClips) {
        const auto track = std::find(source.project->trackOrder.begin(), source.project->trackOrder.end(), clip.trackId);
        const int row = static_cast<int>(std::distance(source.project->trackOrder.begin(), track));
        const double start = project::secondsAtTicks(*source.project, clip.position);
        const double end = project::secondsAtTicks(*source.project, { clip.position.value + clip.length.value });
        if (event.y >= rulerHeight + row * trackHeight + 12 && event.y < rulerHeight + (row + 1) * trackHeight - 12
            && event.x >= headerWidth + start * pixelsPerSecond_ && event.x < headerWidth + end * pixelsPerSecond_) { onMidiEdit(id); return; }
    }
}

void Timeline::mouseDown(const juce::MouseEvent& event)
{
    if (isShowing()) grabKeyboardFocus();
    const auto snapshot = controller_.snapshot();
    for (auto it = snapshot.project->audioClips.rbegin(); it != snapshot.project->audioClips.rend(); ++it) {
        const auto bounds = clipBounds(*snapshot.project, it->second);
        if (!bounds.contains(event.getPosition())) continue;
        selectClip(it->first);
        const auto mode = event.x - bounds.getX() < 8 ? DragMode::trimLeft
            : bounds.getRight() - event.x < 8 ? DragMode::trimRight : DragMode::move;
        gesture_ = Gesture { snapshot, it->first, it->second, it->second, mode, event.position.x };
        return;
    }
    if (event.y >= rulerHeight) selectClip({});
    if (event.x >= headerWidth) { controller_.seek((event.x - headerWidth) / pixelsPerSecond_); repaint(); }
}

void Timeline::mouseDrag(const juce::MouseEvent& event)
{
    if (!gesture_) return;
    auto& gesture = *gesture_;
    const auto& project = *gesture.source.project;
    const auto& original = gesture.original;
    const auto& asset = project.assets.at(original.assetHash);
    auto preview = original;
    const double start = project::secondsAtTicks(project, original.position);
    const double delta = juce::jlimit(-86400.0, 86400.0, (event.position.x - gesture.originX) / pixelsPerSecond_);
    if (gesture.mode == DragMode::move) {
        const auto position = project::ticksAtSeconds(project, juce::jlimit(0.0, 86400.0, start + delta));
        if (!position) return;
        preview.position = *position;
        const int row = (event.y - rulerHeight) / trackHeight;
        if (row >= 0 && row < static_cast<int>(project.trackOrder.size())) {
            const auto& target = project.trackOrder[static_cast<std::size_t>(row)];
            if (project.tracks.at(target).kind == project::TrackKind::audio) preview.trackId = target;
        }
    } else if (gesture.mode == DragMode::trimLeft) {
        const auto earliest = std::max(-original.sourceOffset.value, -static_cast<std::int64_t>(std::floor(start * asset.sampleRateHz)));
        const auto samples = juce::jlimit(earliest, original.sourceLength.value - 1, static_cast<std::int64_t>(std::llround(delta * asset.sampleRateHz)));
        preview.sourceOffset.value += samples; preview.sourceLength.value -= samples;
        const auto position = project::ticksAtSeconds(project, std::max(0.0, start + static_cast<double>(samples) / asset.sampleRateHz));
        if (!position) return;
        preview.position = *position;
    } else {
        preview.sourceLength.value = juce::jlimit(std::int64_t { 1 }, asset.length.value - original.sourceOffset.value,
            original.sourceLength.value + static_cast<std::int64_t>(std::llround(delta * asset.sampleRateHz)));
    }
    preview.fadeIn.value = std::min(preview.fadeIn.value, preview.sourceLength.value);
    preview.fadeOut.value = std::min(preview.fadeOut.value, preview.sourceLength.value - preview.fadeIn.value);
    gesture.preview = preview;
    repaint();
}

void Timeline::mouseUp(const juce::MouseEvent&)
{
    if (!gesture_) return;
    const auto gesture = *gesture_;
    gesture_.reset();
    if (gesture.preview == gesture.original) { repaint(); return; }
    if (gesture.mode == DragMode::move)
        controller_.editClip(project::MoveAudioClip { gesture.clipId, gesture.preview.trackId, gesture.preview.position }, gesture.source);
    else controller_.editClip(project::TrimAudioClip { gesture.clipId, gesture.preview.position, gesture.preview.sourceOffset, gesture.preview.sourceLength }, gesture.source);
    repaint();
}

void Timeline::splitSelected()
{
    const auto snapshot = controller_.snapshot();
    if (selected_.empty()) return;
    if (const auto position = project::ticksAtSeconds(*snapshot.project, controller_.positionSeconds()))
        controller_.editClip(project::SplitAudioClip { selected_, juce::Uuid().toString().toStdString(), *position }, snapshot);
}

void Timeline::deleteSelected()
{
    if (selected_.empty()) return;
    controller_.execute(project::Apply { { project::Erase<project::AudioClip> { selected_ } } });
    selectClip({});
}

bool Timeline::keyPressed(const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey) { gesture_.reset(); repaint(); return true; }
    if (key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey) { deleteSelected(); return true; }
    if (key.getKeyCode() == 'S' && !key.getModifiers().isAnyModifierKeyDown()) { splitSelected(); return true; }
    return false;
}

}
