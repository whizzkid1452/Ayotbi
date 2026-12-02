#include "Timeline.h"
#include "AccessibleSelection.h"
#include "AyotbiLook.h"
#include "MeterMenu.h"
#include "TrackColour.h"
#include "WorkspaceColours.h"
#include "project/ClipLoop.h"
#include "project/RenderPlan.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>

namespace ayotbi::desktop {
namespace {

using namespace workspaceColours;

const juce::Colour grid = separator;

void paintClipSurface(juce::Graphics& g, juce::Rectangle<int> bounds, juce::Colour colour, bool selected)
{
    g.setColour(colour.interpolatedWith(background, 0.77f));
    g.fillRect(bounds);
    g.setColour(colour);
    g.fillRect(bounds.withHeight(21));

    g.setColour(selected ? accent : colour.withAlpha(0.45f));
    g.drawRect(bounds, selected ? 2 : 1);
}

}

class Timeline::TrackHeader final : public juce::Component {
public:
    TrackHeader(Timeline& owner, project::Id id) : owner_(owner), id_(std::move(id))
    {
        addMouseListener(this, true);
        number_.setJustificationType(juce::Justification::centred);
        name_.setMinimumHorizontalScale(0.8f);
        for (auto* label : { &number_, &name_ }) {
            addAndMakeVisible(label);
            label->setInterceptsMouseClicks(false, false);
        }

        for (auto* button : { &enabled_, &mute_, &solo_, &arm_, &monitor_ }) {
            addAndMakeVisible(button);
            button->setLookAndFeel(&headerLook_);
            button->setColour(juce::TextButton::buttonColourId, raised);
            button->setColour(juce::TextButton::buttonOnColourId, accent);
            button->setColour(juce::TextButton::textColourOffId, text);
            button->setColour(juce::TextButton::textColourOnId, accentText);
        }
        enabled_.onClick = [this] { editSwitch(&project::Track::enabled); };
        mute_.onClick = [this] { editSwitch(&project::Track::muted); };
        solo_.onClick = [this] { editSwitch(&project::Track::solo); };
        arm_.onClick = [this] { if (owner_.onTrackInput) owner_.onTrackInput(id_, false); };
        monitor_.onClick = [this] { if (owner_.onTrackInput) owner_.onTrackInput(id_, true); };
        arm_.setColour(juce::TextButton::buttonOnColourId, workspaceColours::recordColour);
        arm_.setColour(juce::TextButton::textColourOnId, juce::Colours::white);
        configureSlider(gain_, juce::Slider::LinearHorizontal, -60, 6);
        configureSlider(pan_, juce::Slider::RotaryHorizontalVerticalDrag, -1, 1);
        gain_.setTextValueSuffix(" dB");
        gain_.setColour(juce::Slider::backgroundColourId, separator);
        gain_.setColour(juce::Slider::trackColourId, secondary.withAlpha(0.7f));
        gain_.setColour(juce::Slider::thumbColourId, workspaceColours::text);
        number_.setFont(juce::FontOptions(captionSize, juce::Font::bold));
        number_.setColour(juce::Label::textColourId, secondary);
        name_.setFont(juce::FontOptions(bodySize, juce::Font::bold));
        enabled_.setTooltip(juce::String::fromUTF8("트랙 켜기·끄기"));
        mute_.setTooltip(juce::String::fromUTF8("음소거"));
        solo_.setTooltip(juce::String::fromUTF8("솔로"));
        arm_.setTooltip(juce::String::fromUTF8("녹음 준비"));
        monitor_.setTooltip(juce::String::fromUTF8("입력 듣기"));
        mute_.setColour(juce::TextButton::buttonOnColourId, muteColour);
        solo_.setColour(juce::TextButton::buttonOnColourId, soloColour);
        arm_.setColour(juce::TextButton::buttonOnColourId, recordColour);
        pan_.setColour(juce::Slider::rotarySliderOutlineColourId, secondary);
        pan_.setColour(juce::Slider::rotarySliderFillColourId, accent);
        gain_.onValueChange = [this] { editMix(true); };
        pan_.onValueChange = [this] { editMix(false); };
    }

    ~TrackHeader() override
    {
        for (auto* button : { &enabled_, &mute_, &solo_, &arm_, &monitor_ }) button->setLookAndFeel(nullptr);
    }

    void sync(const project::ProjectSnapshot& source, std::size_t index)
    {
        const auto& track = source.project->tracks.at(id_);
        const auto name = juce::String::fromUTF8(track.name.c_str())
            + (track.frozen ? juce::String::fromUTF8(" · 고정") : juce::String {});
        number_.setText(juce::String(index + 1), juce::dontSendNotification);
        name_.setText(name, juce::dontSendNotification);
        const auto label = [&](juce::Component& control, const char* purpose) {
            control.setTitle(name + " " + juce::String::fromUTF8(purpose));
        };
        label(enabled_, "트랙 켜기");
        label(mute_, "음소거");
        label(solo_, "솔로");
        label(arm_, "녹음 준비");
        label(monitor_, "입력 듣기");
        label(gain_, "볼륨");
        label(pan_, "팬");
        enabled_.setToggleState(track.enabled, juce::dontSendNotification);
        mute_.setToggleState(track.muted, juce::dontSendNotification);
        solo_.setToggleState(track.solo, juce::dontSendNotification);
        arm_.setToggleState(owner_.armedTracks_.contains(id_), juce::dontSendNotification);
        monitor_.setToggleState(owner_.monitoredTracks_.contains(id_), juce::dontSendNotification);
        gain_.setValue(track.gainDb, juce::dontSendNotification);
        pan_.setValue(track.pan, juce::dontSendNotification);

        const bool input = owner_.controller_.inputActive();
        const bool available = !owner_.controller_.busy() && !owner_.controller_.editingLocked();
        for (auto* button : { &enabled_, &mute_, &solo_ }) button->setEnabled(available && !input);
        gain_.setEnabled(available && !input);
        pan_.setEnabled(available && !input);
        arm_.setEnabled(available && !input && track.enabled && track.kind != project::TrackKind::bus);
        monitor_.setEnabled(available && track.enabled && track.kind != project::TrackKind::bus
            && (!input || owner_.monitoredTracks_.contains(id_)));
    }

    void resized() override
    {
        number_.setBounds(8, 6, 22, 20);
        name_.setBounds(32, 6, getWidth() - 40, 20);
        auto buttons = juce::Rectangle<int> { 32, 30, getWidth() - 40, 20 };
        for (auto* button : { &enabled_, &mute_, &solo_, &arm_, &monitor_ }) {
            button->setBounds(buttons.removeFromLeft(22));
            buttons.removeFromLeft(3);
        }
        const bool mixVisible = getHeight() >= 76;
        gain_.setVisible(mixVisible);
        pan_.setVisible(mixVisible);
        if (!mixVisible) return;
        auto mix = juce::Rectangle<int> { 32, 54, getWidth() - 40, 20 };
        pan_.setBounds(mix.removeFromRight(24).withSizeKeepingCentre(22, 22));
        mix.removeFromRight(6);
        gain_.setBounds(mix);
    }

    void mouseMove(const juce::MouseEvent& event) override
    {
        setMouseCursor(event.eventComponent == this && event.y >= getHeight() - resizeZone
            ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::NormalCursor);
    }

    void mouseDrag(const juce::MouseEvent& event) override
    {
        if (!resizing_) return;
        owner_.resizeTrack(id_, resizeOrigin_ + event.getDistanceFromDragStartY());
    }

    void mouseUp(const juce::MouseEvent&) override
    {
        if (!resizing_) return;
        resizing_ = false;
        if (owner_.onTrackHeightsChanged) owner_.onTrackHeightsChanged();
    }

    void mouseDoubleClick(const juce::MouseEvent& event) override
    {
        if (event.eventComponent != this || event.y < getHeight() - resizeZone) return;
        owner_.resizeTrack(id_, Timeline::defaultTrackHeight);
        if (owner_.onTrackHeightsChanged) owner_.onTrackHeightsChanged();
    }

    bool keyPressed(const juce::KeyPress& key) override
    {
        if (key.getKeyCode() != juce::KeyPress::F10Key || !key.getModifiers().isShiftDown()) return false;

        owner_.showTrackMenu(id_, getScreenBounds());
        return true;
    }

private:
    class HeaderLook final : public AyotbiLook {
    public:
        void drawButtonText(juce::Graphics& g, juce::TextButton& button, bool, bool) override
        {
            const auto state = button.getToggleState();
            const auto id = state ? juce::TextButton::textColourOnId : juce::TextButton::textColourOffId;
            g.setColour(button.findColour(id).withMultipliedAlpha(button.isEnabled() ? 1.0f : 0.45f));
            g.setFont(juce::FontOptions(11.0f, juce::Font::bold));
            g.drawText(button.getButtonText(), button.getLocalBounds(), juce::Justification::centred);
        }
    };

    void mouseDown(const juce::MouseEvent& event) override
    {
        if (event.mods.isPopupMenu()) {
            const auto at = event.getScreenPosition();
            owner_.showTrackMenu(id_, { at.x, at.y, 1, 1 });
        } else if (event.eventComponent == this && event.y >= getHeight() - resizeZone) {
            resizing_ = true;
            resizeOrigin_ = getHeight();
        } else if (event.eventComponent == this) {
            owner_.selectTrack(id_);
            owner_.grabKeyboardFocus();
        }
    }

    void configureSlider(juce::Slider& slider, juce::Slider::SliderStyle style, double minimum, double maximum)
    {
        addAndMakeVisible(slider);
        slider.setSliderStyle(style);
        slider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        slider.setRange(minimum, maximum, 0.01);
        slider.setDoubleClickReturnValue(true, 0);
        slider.setPopupDisplayEnabled(true, false, this);
        slider.onDragStart = [this] {
            mixSource_ = owner_.controller_.snapshot();
            mixGroup_ = juce::Uuid().toString().toStdString();
        };
        slider.onDragEnd = [this] { mixGroup_.reset(); };
    }

    void editSwitch(bool project::Track::* field)
    {
        owner_.toggleTrackSwitch(id_, field);
    }

    void editMix(bool gain)
    {
        const auto source = owner_.controller_.snapshot();
        if (mixGroup_ && (source.generation != mixSource_.generation || source.revision != mixSource_.revision)) return;
        const auto found = source.project->tracks.find(id_);
        if (found == source.project->tracks.end()) return;

        const auto& track = found->second;
        if (owner_.controller_.editMixer(id_, {
            gain ? gain_.getValue() : track.gainDb, gain ? track.pan : pan_.getValue(), track.muted, track.solo
        }, source, mixGroup_)) mixSource_ = owner_.controller_.snapshot();
    }

    static constexpr int resizeZone = 5;
    Timeline& owner_;
    project::Id id_;
    bool resizing_ = false;
    int resizeOrigin_ = 0;
    project::ProjectSnapshot mixSource_;
    std::optional<project::Id> mixGroup_;
    HeaderLook headerLook_;
    juce::Label number_, name_;
    juce::TextButton enabled_ { juce::String::fromUTF8("⏻") }, mute_ { "M" }, solo_ { "S" }, arm_ { "R" }, monitor_ { "I" };
    juce::Slider gain_, pan_;
};

class Timeline::FolderHeader final : public juce::Component {
public:
    FolderHeader(Timeline& timeline, project::Id id) : timeline_(timeline), id_(std::move(id))
    {
        addAndMakeVisible(collapse_);
        addAndMakeVisible(menu_);
        collapse_.onClick = [this] { timeline_.toggleFolder(id_); };
        menu_.setTitle(juce::String::fromUTF8("트랙 폴더 메뉴"));
        menu_.onClick = [this] { timeline_.showFolderMenu(id_, menu_.getScreenBounds()); };
    }

    void sync(const project::TrackFolder& folder)
    {
        const auto label = juce::String::fromUTF8(folder.collapsed ? "▸  " : "▾  ") + juce::String::fromUTF8(folder.name.c_str());
        collapse_.setButtonText(label);
        collapse_.setTooltip(juce::String::fromUTF8(folder.collapsed ? "하위 트랙 펼치기" : "하위 트랙 접기"));
        menu_.setButtonText(juce::String::fromUTF8(folder.linkedEditing ? "연결 · …" : "…"));
        const bool available = !timeline_.controller_.inputActive() && !timeline_.controller_.editingLocked() && !timeline_.controller_.busy();
        collapse_.setEnabled(available);
        menu_.setEnabled(available);
    }

private:
    void resized() override
    {
        auto area = getLocalBounds().reduced(5, 6);
        menu_.setBounds(area.removeFromRight(57));
        area.removeFromRight(3);
        collapse_.setBounds(area);
    }

    Timeline& timeline_;
    project::Id id_;
    juce::TextButton collapse_, menu_;
};

Timeline::Timeline(DesktopController& controller, const ShortcutSettings& shortcuts)
    : controller_(controller), shortcuts_(shortcuts)
{
    formats_.registerBasicFormats();
    setWantsKeyboardFocus(true);
    setMouseClickGrabsKeyboardFocus(false);
    setAccessible(true);
    setHasFocusOutline(true);
    setTitle(juce::String::fromUTF8("오디오·미디 타임라인"));
    setDescription(juce::String::fromUTF8("위아래 화살표로 트랙, 좌우 화살표로 클립을 선택합니다. Shift와 좌우 화살표로 클립을 옮기고 Enter로 MIDI 노트를 편집합니다. 곡 시작 표시를 왼쪽으로 끌어 곡 앞에 마디를 추가합니다. 눈금 위쪽을 드래그해 루프와 내보내기 범위를 정합니다."));
}

Timeline::~Timeline()
{
    for (auto& [hash, thumbnail] : thumbnails_) { (void)hash; thumbnail->removeChangeListener(this); }
}

void Timeline::refresh(int minimumWidth, int minimumHeight)
{
    lastMinimumWidth_ = minimumWidth;
    lastMinimumHeight_ = minimumHeight;
    const auto snapshot = controller_.snapshot();
    if (gesture_ && (gesture_->source.generation != snapshot.generation || gesture_->source.revision != snapshot.revision)) gesture_.reset();
    if (loopGesture_ && (loopGesture_->source.generation != snapshot.generation || loopGesture_->source.revision != snapshot.revision))
        loopGesture_.reset();
    if (projectStartDrag_ && (projectStartDrag_->source.generation != snapshot.generation
        || projectStartDrag_->source.revision != snapshot.revision))
        projectStartDrag_.reset();
    const auto& project = *snapshot.project;
    auto valid = selected_;
    std::erase_if(valid, [&](const auto& id) { return !project.audioClips.contains(id) && !project.midiClips.contains(id); });
    if (generation_ != snapshot.generation) {
        valid.clear();
        selectedTrack_.clear();
        automationLane_.clear();
        playheadGrabOffset_.reset();
        songRange_.reset();
        if (clipboard_ && (clipboard_->source->id != project.id || clipboardFolder_ != controller_.folder()))
            clipboard_.reset();
        for (auto& [hash, thumbnail] : thumbnails_) { (void)hash; thumbnail->removeChangeListener(this); }
        thumbnails_.clear();
        generation_ = snapshot.generation;
    }

    rows_ = project::arrangementTrackRows(project);
    if (!project.tracks.contains(selectedTrack_)) selectedTrack_.clear();
    selectClips(std::move(valid), primary_);
    updateAccessibleSelection();
    automationTrack_.reset();
    const auto lane = project.automation.find(automationLane_);
    if (lane != project.automation.end()) {
        const auto& target = lane->second;
        for (std::size_t index = 0; index < rows_.size(); ++index) {
            if (rows_[index].folder) continue;

            const auto& track = rows_[index].id;
            const auto& chain = project.tracks.at(track).pluginChain;
            const bool ownsLane = target.target == project::AutomationTarget::pluginParameter
                ? std::find(chain.begin(), chain.end(), target.targetId) != chain.end() : track == target.targetId;
            if (ownsLane) {
                automationTrack_ = index;
                break;
            }
        }
    }

    rowHeights_.clear();
    for (const auto& row : rows_) {
        const auto stored = trackHeights_.find(row.id);
        rowHeights_.push_back(row.folder ? minimumTrackHeight : stored == trackHeights_.end() ? defaultTrackHeight : stored->second);
    }

    rulerTicksTop_ = barLabelHeight + (project.markers.empty() ? 0 : markerLabelHeight);
    refreshTrackHeaders(snapshot);
    if (compSource_ != snapshot.project) {
        comp_ = project::compileCompClips(project);
        compSource_ = snapshot.project;
    }

    double duration = 16;
    const auto lastTimePoint = std::max(project.tempoMap.back().position, project.timeSignatures.back().position);
    duration = std::max(duration, project::secondsAtTicks(project, lastTimePoint) + 4);
    if (const auto loop = controller_.playbackLoop())
        duration = std::max(duration, project::secondsAtTicks(project, loop->end) + 4);
    const auto audioDuration = [&](const auto& clips) {
        for (const auto& [id, clip] : clips) {
            (void)id;
            duration = std::max(duration, project::audioClipSecondsAtSample(project, clip, clip.playbackLength().value) + 4);
        }
    };
    const auto midiDuration = [&](const auto& clips) {
        for (const auto& [id, clip] : clips) {
            (void)id;
            duration = std::max(duration, project::secondsAtTicks(project, { clip.position.value + clip.playbackLength().value }) + 4);
        }
    };
    audioDuration(project.audioClips);
    audioDuration(comp_.audio);
    midiDuration(project.midiClips);
    midiDuration(comp_.midi);
    for (const auto& [id, marker] : project.markers) {
        (void)id;
        duration = std::max(duration, std::min(86400.0, project::secondsAtTicks(project, marker.position)) + 4);
    }
    if (automationTrack_)
        for (const auto& [id, point] : lane->second.points) {
            (void)id;
            duration = std::max(duration, std::min(86400.0, project::secondsAtTicks(project, point.position)) + 4);
        }

    setSize(std::max(minimumWidth, headerWidth + static_cast<int>(duration * zoom())),
        std::max(minimumHeight, rowTop(rows_.size())));
    automationCurve_.setVisible(automationTrack_.has_value());
    if (automationTrack_) {
        automationCurve_.setLane(automationLane_);
        automationCurve_.setTimelineScale(zoom());
        automationCurve_.setBounds(headerWidth, rowTop(*automationTrack_) + rowHeight(*automationTrack_), getWidth() - headerWidth, automationHeight);
    }
    repaint();
}

void Timeline::showAutomationLane(project::Id lane)
{
    automationLane_ = std::move(lane);
    if (!automationCurve_.getParentComponent()) addChildComponent(automationCurve_);
}

int Timeline::rowHeight(std::size_t index) const
{
    return index < rowHeights_.size() ? rowHeights_[index] : defaultTrackHeight;
}

int Timeline::rowTop(std::size_t index) const
{
    const auto addedHeight = automationTrack_ && index > *automationTrack_ ? automationHeight : 0;
    int top = rulerHeight() + addedHeight;
    for (std::size_t row = 0; row < index; ++row) top += rowHeight(row);
    return top;
}

void Timeline::setTrackHeights(std::map<project::Id, int> heights)
{
    for (auto& [id, height] : heights) {
        (void)id;
        height = juce::jlimit(minimumTrackHeight, maximumTrackHeight, height);
    }
    trackHeights_ = std::move(heights);
}

void Timeline::resizeTrack(const project::Id& id, int height)
{
    height = juce::jlimit(minimumTrackHeight, maximumTrackHeight, height);
    if (height == defaultTrackHeight) trackHeights_.erase(id);
    else trackHeights_[id] = height;
    refresh(lastMinimumWidth_, lastMinimumHeight_);
}

void Timeline::zoomBy(double factor)
{
    setZoom(zoom() * factor);
    refresh(lastMinimumWidth_, lastMinimumHeight_);
    if (onZoomChanged) onZoomChanged();
}

void Timeline::mouseMagnify(const juce::MouseEvent&, float scaleFactor)
{
    zoomBy(static_cast<double>(scaleFactor));
}

void Timeline::mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel)
{
    if (event.mods.isCommandDown()) {
        zoomBy(std::pow(1.15, static_cast<double>(wheel.deltaY) * 4.0));
        return;
    }
    Component::mouseWheelMove(event, wheel);
}

std::optional<std::size_t> Timeline::rowFor(const project::Id& id) const
{
    const auto found = std::ranges::find(rows_, id, &project::TrackRow::id);
    if (found == rows_.end()) return {};

    return static_cast<std::size_t>(found - rows_.begin());
}

std::optional<std::size_t> Timeline::trackRowAt(int y) const
{
    if (y < rulerHeight()) return {};

    if (automationTrack_) {
        const auto automationTop = rowTop(*automationTrack_) + rowHeight(*automationTrack_);
        if (y >= automationTop && y < automationTop + automationHeight) return automationTrack_;
        if (y >= automationTop + automationHeight) y -= automationHeight;
    }

    int top = rulerHeight();
    for (std::size_t row = 0; row < rows_.size(); ++row) {
        top += rowHeight(row);
        if (y < top) return rows_[row].folder ? std::nullopt : std::optional { row };
    }
    return std::nullopt;
}

void Timeline::setInputTracks(std::set<project::Id> armed, std::set<project::Id> monitored)
{
    if (armedTracks_ == armed && monitoredTracks_ == monitored) return;

    armedTracks_ = std::move(armed);
    monitoredTracks_ = std::move(monitored);
    refreshTrackHeaders(controller_.snapshot());
}

void Timeline::refreshTrackHeaders(const project::ProjectSnapshot& source)
{
    const auto& project = *source.project;
    std::erase_if(trackHeaders_, [&](const auto& entry) { return !project.tracks.contains(entry.first); });
    std::erase_if(folderHeaders_, [&](const auto& entry) { return !project.trackFolders.contains(entry.first); });
    for (auto& [id, header] : trackHeaders_) header->setVisible(rowFor(id).has_value());
    for (auto& [id, header] : folderHeaders_) header->setVisible(rowFor(id).has_value());

    for (std::size_t index = 0; index < rows_.size(); ++index) {
        const auto& row = rows_[index];
        const auto indent = row.depth * 10;
        const juce::Rectangle<int> bounds { indent, rowTop(index), headerWidth - indent, rowHeight(index) };
        if (row.folder) {
            auto& header = folderHeaders_[row.id];
            if (!header) {
                header = std::make_unique<FolderHeader>(*this, row.id);
                addAndMakeVisible(*header);
            }
            header->setBounds(bounds);
            header->sync(project.trackFolders.at(row.id));
            continue;
        }

        auto& header = trackHeaders_[row.id];
        if (!header) {
            header = std::make_unique<TrackHeader>(*this, row.id);
            addAndMakeVisible(*header);
        }

        header->setBounds(bounds);
        const auto trackIndex = std::ranges::find(project.trackOrder, row.id) - project.trackOrder.begin();
        header->sync(source, static_cast<std::size_t>(trackIndex));
    }
}

void Timeline::showTrackMenu(const project::Id& id, juce::Rectangle<int> anchor)
{
    const auto source = controller_.snapshot();
    const auto& order = source.project->trackOrder;
    const auto found = std::find(order.begin(), order.end(), id);
    if (found == order.end() || controller_.inputActive() || controller_.editingLocked()) return;

    const auto position = static_cast<std::size_t>(std::distance(order.begin(), found));
    juce::PopupMenu menu;
    menu.addItem(1, juce::String::fromUTF8("이름 바꾸기"));
    juce::PopupMenu colours;
    const auto current = trackColourIndex(*source.project, id);
    for (int index = 0; index < project::trackColourCount; ++index)
        colours.addColouredItem(100 + index, juce::String::fromUTF8("■  ") + juce::String::fromUTF8(trackColourNames[index]),
            trackColour(static_cast<std::size_t>(index)), true, static_cast<std::size_t>(index) == current);
    colours.addSeparator();
    colours.addItem(99, juce::String::fromUTF8("위치에 따른 색"), source.project->tracks.at(id).colour.has_value());
    menu.addSubMenu(juce::String::fromUTF8("색"), colours);
    juce::PopupMenu folders;
    const auto currentFolder = source.project->tracks.at(id).folderId;
    const auto safe = juce::Component::SafePointer<Timeline>(this);
    folders.addItem(juce::String::fromUTF8("새 폴더…"), true, false, [safe, id] {
        if (safe) safe->showFolderNameEditor({}, id);
    });
    const auto placeTrack = [safe, source, id](std::optional<project::Id> folder) {
        if (safe) safe->controller_.applyClipCommands(project::setTrackFolder(*source.project, id, std::move(folder)), source);
    };
    folders.addItem(juce::String::fromUTF8("최상위"), currentFolder.has_value(), !currentFolder,
        [placeTrack] { placeTrack({}); });
    for (const auto& [folderId, folder] : source.project->trackFolders)
        folders.addItem(juce::String::fromUTF8(folder.name.c_str()), currentFolder != folderId, currentFolder == folderId,
            [placeTrack, folderId] { placeTrack(folderId); });
    menu.addSubMenu(juce::String::fromUTF8("트랙 폴더"), folders);

    std::optional<std::size_t> previous, next;
    for (std::size_t index = 0; index < order.size(); ++index) {
        if (index == position || source.project->tracks.at(order[index]).folderId != currentFolder) continue;

        if (index < position) previous = index;
        else {
            next = index;
            break;
        }
    }
    menu.addItem(2, juce::String::fromUTF8("위로 이동"), previous.has_value());
    menu.addItem(3, juce::String::fromUTF8("아래로 이동"), next.has_value());
    menu.addSeparator();
    menu.addItem(4, juce::String::fromUTF8("트랙 삭제…"));
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea(anchor).withParentComponent(this),
        [safe, source, id, previous, next](int choice) {
            if (!safe) return;

            if (choice == 1) safe->showRenameTrack(id, source);
            if (choice == 99 || (choice >= 100 && choice < 100 + project::trackColourCount)) {
                const auto latest = safe->controller_.snapshot();
                if (latest.generation != source.generation || latest.revision != source.revision) return;
                auto track = latest.project->tracks.at(id);
                track.colour = choice == 99 ? std::optional<int> {} : std::optional<int> { choice - 100 };
                safe->controller_.execute(project::Apply { { project::Put<project::Track> { id, std::move(track), project::PutMode::replace } } });
            }
            if (choice == 2 && previous) safe->controller_.moveTrack(id, *previous, source);
            if (choice == 3 && next) safe->controller_.moveTrack(id, *next, source);
            if (choice == 4) safe->confirmDeleteTrack(id, source);
        });
}

void Timeline::toggleFolder(const project::Id& id)
{
    const auto source = controller_.snapshot();
    const auto found = source.project->trackFolders.find(id);
    if (found == source.project->trackFolders.end()) return;

    auto folder = found->second;
    folder.collapsed = !folder.collapsed;
    controller_.applyClipCommands(project::Apply { { project::Put<project::TrackFolder> { id, std::move(folder), project::PutMode::replace } } }, source);
}

void Timeline::showFolderMenu(const project::Id& id, juce::Rectangle<int> anchor)
{
    const auto source = controller_.snapshot();
    const auto found = source.project->trackFolders.find(id);
    if (found == source.project->trackFolders.end()) return;

    const auto safe = juce::Component::SafePointer<Timeline>(this);
    const auto update = [safe, source, id](project::TrackFolder folder) {
        if (safe)
            safe->controller_.applyClipCommands(project::Apply { { project::Put<project::TrackFolder> { id, std::move(folder), project::PutMode::replace } } }, source);
    };
    const auto& folder = found->second;
    juce::PopupMenu menu, parents;
    menu.addItem(juce::String::fromUTF8("이름 바꾸기…"), [safe, id] {
        if (safe) safe->showFolderNameEditor(id, {});
    });
    menu.addItem(juce::String::fromUTF8("동일 시작 위치 클립 연결 편집"), true, folder.linkedEditing, [update, folder] {
        auto edited = folder;
        edited.linkedEditing = !edited.linkedEditing;
        update(std::move(edited));
    });
    const auto place = [folder, update](std::optional<project::Id> parent) {
        auto edited = folder;
        edited.parentId = std::move(parent);
        update(std::move(edited));
    };
    parents.addItem(juce::String::fromUTF8("최상위"), folder.parentId.has_value(), !folder.parentId,
        [place] { place({}); });
    for (const auto& [parentId, parent] : source.project->trackFolders) {
        if (parentId == id) continue;

        parents.addItem(juce::String::fromUTF8(parent.name.c_str()), folder.parentId != parentId, folder.parentId == parentId,
            [place, parentId] { place(parentId); });
    }
    menu.addSubMenu(juce::String::fromUTF8("상위 폴더"), parents);
    menu.addItem(juce::String::fromUTF8("폴더 풀기"), [safe, source, id] {
        if (safe) safe->controller_.applyClipCommands(project::removeTrackFolder(*source.project, id), source);
    });
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea(anchor).withParentComponent(this));
}

void Timeline::showFolderNameEditor(std::optional<project::Id> folder, std::optional<project::Id> track)
{
    const auto source = controller_.snapshot();
    if (track && !source.project->tracks.contains(*track)) return;
    if (folder && !source.project->trackFolders.contains(*folder)) return;

    juce::String currentName;
    if (folder) currentName = juce::String::fromUTF8(source.project->trackFolders.at(*folder).name.c_str());
    auto* dialog = new juce::AlertWindow(juce::String::fromUTF8(folder ? "폴더 이름 바꾸기" : "새 트랙 폴더"),
        {}, juce::MessageBoxIconType::NoIcon, getTopLevelComponent());
    dialog->addTextEditor("folder-name", currentName, juce::String::fromUTF8("폴더 이름"));
    dialog->addButton(juce::String::fromUTF8("적용"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    dialog->addButton(juce::String::fromUTF8("취소"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    dialog->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe = juce::Component::SafePointer<Timeline>(this), source, folder, track, dialog](int choice) {
            if (!safe || choice != 1) return;

            const auto name = dialog->getTextEditorContents("folder-name").trim().toStdString();
            const auto id = folder.value_or(juce::Uuid().toString().toStdString());
            project::Apply edit;
            if (folder) {
                auto existing = source.project->trackFolders.at(id);
                existing.name = name;
                edit.commands.emplace_back(project::Put<project::TrackFolder> { id, std::move(existing), project::PutMode::replace });
            } else if (track) {
                auto child = source.project->tracks.at(*track);
                edit.commands.emplace_back(project::Put<project::TrackFolder> { id, { name, child.folderId } });
                child.folderId = id;
                edit.commands.emplace_back(project::Put<project::Track> { *track, std::move(child), project::PutMode::replace });
            }

            safe->controller_.applyClipCommands(std::move(edit), source);
        }), true);
}

void Timeline::showRenameTrack(const project::Id& id, const project::ProjectSnapshot& source)
{
    const auto track = source.project->tracks.find(id);
    if (track == source.project->tracks.end()) return;

    auto dialog = std::make_shared<juce::AlertWindow>(juce::String::fromUTF8("트랙 이름 바꾸기"), juce::String {},
        juce::MessageBoxIconType::NoIcon, this);
    dialog->addTextEditor("track-name", juce::String(track->second.name), juce::String::fromUTF8("트랙 이름"));
    dialog->addButton(juce::String::fromUTF8("적용"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    dialog->addButton(juce::String::fromUTF8("취소"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    dialog->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe = juce::Component::SafePointer<Timeline>(this), dialog, id, source](int choice) {
            if (safe && choice == 1)
                safe->controller_.renameTrack(id, dialog->getTextEditorContents("track-name"), source);
        }));
    if (auto* field = dialog->getTextEditor("track-name")) {
        field->grabKeyboardFocus();
        field->selectAll();
    }
}

void Timeline::setZoom(double pixelsPerSecond) { controller_.setTimelineZoom(pixelsPerSecond); }

juce::Rectangle<int> Timeline::clipBounds(const project::Id& trackId, double startSeconds, double lengthSeconds) const
{
    const auto row = rowFor(trackId);
    if (!row) return {};

    return { headerWidth + static_cast<int>(startSeconds * zoom()), rowTop(*row) + 4,
        std::max(2, static_cast<int>(lengthSeconds * zoom())), rowHeight(*row) - 8 };
}

juce::Rectangle<int> Timeline::clipBounds(const project::Project& project, const project::AudioClip& clip) const
{
    const auto start = project::secondsAtTicks(project, clip.position);
    const auto end = project::audioClipSecondsAtSample(project, clip, clip.playbackLength().value);
    return clipBounds(clip.trackId, start, end - start);
}

juce::Rectangle<int> Timeline::clipBounds(const project::Project& project, const project::MidiClip& clip) const
{
    const auto start = project::secondsAtTicks(project, clip.position);
    const auto end = project::secondsAtTicks(project, { clip.position.value + clip.playbackLength().value });
    return clipBounds(clip.trackId, start, end - start);
}

template <typename Clips>
const typename Clips::value_type* Timeline::clipAt(const project::Project& project, const Clips& clips, juce::Point<int> point) const
{
    const auto hit = std::find_if(clips.rbegin(), clips.rend(), [&](const auto& entry) {
        return clipBounds(project, entry.second).contains(point);
    });
    return hit == clips.rend() ? nullptr : &*hit;
}

template <typename Clip>
const Clip& Timeline::clipForPaint(const project::Id& id, const Clip& stored) const
{
    if (!gesture_) return stored;

    const auto pending = gesture_->moved.find(id);
    return pending == gesture_->moved.end() ? stored : std::get<Clip>(pending->second);
}

std::optional<DesktopController::ImportPlacement> Timeline::importPlacement(juce::Point<int> point) const
{
    if (point.x < headerWidth || point.y < rulerHeight()) return {};

    const auto source = controller_.snapshot();
    const auto position = tickAtRuler(*source.project, static_cast<float>(point.x), controller_.gridDivision());
    if (!position) return {};

    const auto row = trackRowAt(point.y);
    if (row) {
        const auto track = source.project->tracks.find(rows_[*row].id);
        if (track != source.project->tracks.end() && track->second.kind == project::TrackKind::audio)
            return DesktopController::ImportPlacement { track->first, *position };
    }
    return DesktopController::ImportPlacement { {}, *position };
}

void Timeline::setChangeMarks(ChangeMarks marks)
{
    if (marks == changeMarks_) return;
    changeMarks_ = std::move(marks);
    repaint();
}

bool Timeline::isInterestedInDragSource(const SourceDetails& details)
{
    return details.description.toString().startsWith("ayotbi-sound:") && !controller_.inputActive() && !controller_.editingLocked();
}

void Timeline::itemDragEnter(const SourceDetails& details) { itemDragMove(details); }

void Timeline::itemDragMove(const SourceDetails& details)
{
    dropPoint_ = details.localPosition;
    repaint();
}

void Timeline::itemDragExit(const SourceDetails&)
{
    dropPoint_.reset();
    repaint();
}

void Timeline::itemDropped(const SourceDetails& details)
{
    dropPoint_.reset();
    repaint();
    const auto file = juce::File(details.description.toString().fromFirstOccurrenceOf("ayotbi-sound:", false, false));
    if (!file.existsAsFile()) return;

    const auto placement = importPlacement(details.localPosition);
    if (!placement) return;

    if (onSoundDropped) onSoundDropped(file);
    controller_.importFile(file, placement);
}

void Timeline::selectClip(project::Id id)
{
    if (id.empty()) selectClips({});
    else selectClips(project::linkedClips(*controller_.snapshot().project, id), id);
}

void Timeline::selectTrack(project::Id id)
{
    if (!controller_.snapshot().project->tracks.contains(id) || selectedTrack_ == id) return;

    selectedTrack_ = std::move(id);
    const bool hadSelection = !selected_.empty();
    selectClips({});
    if (!hadSelection) {
        updateAccessibleSelection();
        if (onSelection) onSelection();
    }
    repaint();
}

void Timeline::selectClips(std::set<project::Id> ids, project::Id primary)
{
    if (!ids.contains(primary)) primary = ids.empty() ? project::Id {} : *ids.begin();
    if (selected_ == ids && primary_ == primary) return;

    selected_ = std::move(ids);
    primary_ = std::move(primary);
    const auto source = controller_.snapshot();
    if (const auto clip = source.project->audioClips.find(primary_); clip != source.project->audioClips.end())
        selectedTrack_ = clip->second.trackId;
    else if (const auto midi = source.project->midiClips.find(primary_); midi != source.project->midiClips.end())
        selectedTrack_ = midi->second.trackId;
    updateAccessibleSelection();
    if (onSelection) onSelection();
    repaint();
}

void Timeline::selectAll()
{
    const auto source = controller_.snapshot();
    std::set<project::Id> ids;
    for (const auto& entry : source.project->audioClips) ids.insert(entry.first);
    for (const auto& entry : source.project->midiClips) ids.insert(entry.first);

    selectClips(std::move(ids), primary_);
}

void Timeline::copySelected(bool cut)
{
    const auto source = controller_.snapshot();
    auto copy = project::copyClips(source, selected_);
    auto* copied = std::get_if<project::ClipClipboard>(&copy);
    if (!copied) return;

    if (cut && !controller_.applyClipCommands(project::planDeleteClips(*source.project, selected_), source)) return;

    clipboard_ = std::move(*copied);
    clipboardFolder_ = controller_.folder();
    if (cut) selectClips({});
}

void Timeline::paste(const project::ClipClipboard& clipboard, project::Ticks position, const project::ProjectSnapshot& source,
    project::MidiPasteMode mode)
{
    auto planned = project::planPasteClips(*source.project, clipboard, position,
        [] { return juce::Uuid().toString().toStdString(); }, mode);
    if (auto* copied = std::get_if<project::PastedClips>(&planned)) {
        if (controller_.applyClipCommands(std::move(copied->edit), source))
            selectClips(std::move(copied->ids));
    } else {
        controller_.applyClipCommands(std::get<project::ValidationIssues>(std::move(planned)), source);
    }
}

void Timeline::pasteCopied()
{
    if (!clipboard_ || clipboardFolder_ != controller_.folder()) return;

    const auto source = controller_.snapshot();
    const auto position = project::ticksAtSeconds(*source.project, controller_.positionSeconds());
    if (position) paste(*clipboard_, controller_.snapArrangementPosition(*source.project, *position), source);
}

void Timeline::duplicateSelected(project::MidiPasteMode mode)
{
    const auto source = controller_.snapshot();
    const auto copied = project::copyClips(source, selected_);
    if (const auto* selection = std::get_if<project::ClipClipboard>(&copied))
        paste(*selection, selection->end, source, mode);
}

void Timeline::editClipRepetitions()
{
    if (selected_.size() != 1) return;

    const auto source = controller_.snapshot();
    const auto& project = *source.project;
    const auto clip = primary_;
    const auto repeatCount = [](auto period, auto length) {
        return 1 + (length.value - 1) / period.value;
    };
    std::int64_t repetitions = 1;
    if (const auto audio = project.audioClips.find(clip); audio != project.audioClips.end())
        repetitions = repeatCount(audio->second.sourceLength, audio->second.playbackLength());
    else if (const auto midi = project.midiClips.find(clip); midi != project.midiClips.end())
        repetitions = repeatCount(midi->second.length, midi->second.playbackLength());
    else
        return;

    const auto title = juce::String::fromUTF8("클립 반복");
    auto* dialog = new juce::AlertWindow(title, {}, juce::MessageBoxIconType::NoIcon, getTopLevelComponent());
    dialog->addTextEditor("repetitions", juce::String(repetitions),
        juce::String::fromUTF8("재생 횟수 (1~") + juce::String(project::maxClipRepetitions) + ")");
    dialog->getTextEditor("repetitions")->setInputRestrictions(3, "0123456789");
    const auto apply = juce::String::fromUTF8("적용");
    dialog->addButton(apply, 1, juce::KeyPress(juce::KeyPress::returnKey));
    dialog->addButton(juce::String::fromUTF8("취소"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    dialog->getTextEditor("repetitions")->onTextChange = [dialog, apply] {
        const auto count = dialog->getTextEditorContents("repetitions").getIntValue();
        dialog->getButton(apply)->setEnabled(count >= 1 && count <= project::maxClipRepetitions);
    };
    dialog->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe = juce::Component::SafePointer(this), dialog, source, clip](int choice) {
            if (!safe || choice != 1) return;

            const auto count = dialog->getTextEditorContents("repetitions").getIntValue();
            safe->controller_.applyClipCommands(project::planClipRepetition(*source.project, clip, count), source);
        }), true);
}

void Timeline::editClipSourceOffset()
{
    if (selected_.size() != 1 || controller_.inputActive() || controller_.automationRecording() || controller_.editingLocked()) return;

    const auto source = controller_.snapshot();
    const auto id = primary_;
    const auto range = project::clipSourceOffset(*source.project, id);
    if (!range || range->maximum <= 0) return;

    const auto caption = [](const char* value) { return juce::String::fromUTF8(value); };
    auto* dialog = new juce::AlertWindow(caption("클립 내용 이동"),
        caption("타임라인의 시작과 끝을 고정한 채 클립이 읽는 원본 구간을 바꿉니다."),
        juce::MessageBoxIconType::NoIcon, getTopLevelComponent());
    const auto unit = range->unit == project::ClipSourceOffset::Unit::samples ? caption("샘플") : caption("틱");
    dialog->addTextEditor("offset", juce::String(static_cast<juce::int64>(range->current)),
        caption("원본 시작 (0~") + juce::String(static_cast<juce::int64>(range->maximum)) + " " + unit + ")");
    auto* input = dialog->getTextEditor("offset");
    input->setInputRestrictions(19, "0123456789");
    const auto read = [input, limit = range->maximum]() -> std::optional<std::int64_t> {
        const auto value = input->getText().toStdString();
        std::int64_t offset = 0;
        const auto end = value.data() + value.size();
        const auto parsed = std::from_chars(value.data(), end, offset);
        if (parsed.ec != std::errc {} || parsed.ptr != end || offset < 0 || offset > limit) return {};
        return offset;
    };

    const auto apply = caption("이동");
    dialog->addButton(apply, 1, juce::KeyPress(juce::KeyPress::returnKey));
    dialog->addButton(caption("취소"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    input->onTextChange = [dialog, apply, read] { dialog->getButton(apply)->setEnabled(read().has_value()); };
    dialog->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe = juce::Component::SafePointer(this), source, id, read](int choice) {
            if (!safe || choice != 1) return;
            if (const auto offset = read())
                safe->controller_.applyClipCommands(project::planSlipClip(*source.project, id, *offset), source);
        }), true);
}

void Timeline::showEditMenu(juce::Point<int> screenPosition)
{
    const bool hasSelection = !selected_.empty();
    const auto source = controller_.snapshot();
    const bool midiOnly = hasSelection && std::ranges::all_of(selected_, [&](const auto& id) {
        return source.project->midiClips.contains(id);
    });
    const auto offset = selected_.size() == 1 ? project::clipSourceOffset(*source.project, primary_) : std::nullopt;
    juce::PopupMenu menu;
    menu.addItem(1, juce::String::fromUTF8("잘라내기"), hasSelection);
    menu.addItem(2, juce::String::fromUTF8("복사"), hasSelection);
    menu.addItem(3, juce::String::fromUTF8("붙여넣기"), clipboard_.has_value());
    menu.addItem(4, juce::String::fromUTF8("복제"), hasSelection);
    menu.addItem(7, juce::String::fromUTF8("MIDI 연결 복제"), midiOnly);
    menu.addItem(8, juce::String::fromUTF8("클립 반복…"), selected_.size() == 1);
    menu.addItem(10, juce::String::fromUTF8("클립 내용 이동…"), offset && offset->maximum > 0
        && !controller_.inputActive() && !controller_.automationRecording() && !controller_.editingLocked());
    menu.addItem(9, juce::String::fromUTF8("선택 클립 통합"), hasSelection && !controller_.busy() && !controller_.inputActive()
        && !controller_.automationRecording() && !controller_.editingLocked());
    menu.addItem(5, juce::String::fromUTF8("삭제"), hasSelection);
    menu.addSeparator();
    menu.addItem(6, juce::String::fromUTF8("모든 클립 선택"));

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea({ screenPosition.x, screenPosition.y, 1, 1 }),
        [safe = juce::Component::SafePointer(this)](int action) {
            if (!safe) return;
            switch (action) {
                case 1: safe->copySelected(true); break;
                case 2: safe->copySelected(false); break;
                case 3: safe->pasteCopied(); break;
                case 4: safe->duplicateSelected(); break;
                case 5: safe->deleteSelected(); break;
                case 6: safe->selectAll(); break;
                case 7: safe->duplicateSelected(project::MidiPasteMode::linkPattern); break;
                case 8: safe->editClipRepetitions(); break;
                case 10: safe->editClipSourceOffset(); break;
                case 9:
                    safe->controller_.consolidateClips(safe->selected_, [safe](project::Id clip) {
                        if (safe) safe->selectClip(std::move(clip));
                    });
                    break;
                default: break;
            }
        });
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

void Timeline::paintPlaybackLoop(juce::Graphics& g, const project::Project& project) const
{
    auto loop = controller_.playbackLoop();
    if (loopGesture_ && !loopGesture_->songForm) {
        const auto begin = std::min(loopGesture_->origin, loopGesture_->current);
        const auto end = std::max(loopGesture_->origin, loopGesture_->current);
        loop = PlaybackLoop { begin, end, true };
    }
    if (!loop || loop->begin == loop->end) return;

    const auto left = headerWidth + static_cast<int>(project::secondsAtTicks(project, loop->begin) * zoom());
    const auto right = headerWidth + static_cast<int>(project::secondsAtTicks(project, loop->end) * zoom());
    if (right <= left) return;

    const bool punch = controller_.punchRange().has_value();
    const auto colour = punch ? workspaceColours::punchColour : accent;
    const bool active = punch || loop->enabled;
    constexpr int rangeCapHeight = 2 * rangeLineHeight;

    g.setColour(colour.withAlpha(active ? 0.055f : 0.02f));
    g.fillRect(left, rulerHeight(), right - left, getHeight() - rulerHeight());
    g.setColour(colour.withAlpha(active ? 0.26f : 0.1f));
    g.fillRect(left, 0, right - left, barLabelHeight);
    g.setColour(colour.withAlpha(active ? 0.9f : 0.35f));
    g.fillRect(left, barLabelHeight - rangeLineHeight, right - left, rangeLineHeight);
    g.fillRect(left, barLabelHeight - rangeCapHeight, 2, rangeCapHeight);
    g.fillRect(right - 2, barLabelHeight - rangeCapHeight, 2, rangeCapHeight);
}

void Timeline::paintSongRange(juce::Graphics& g, const project::Project& project) const
{
    auto range = songRange_;
    if (loopGesture_ && loopGesture_->songForm)
        range = project::TakeRange { std::min(loopGesture_->origin, loopGesture_->current),
            std::max(loopGesture_->origin, loopGesture_->current) };
    if (!range) return;

    const auto left = headerWidth + static_cast<int>(project::secondsAtTicks(project, range->begin) * zoom());
    const auto right = headerWidth + static_cast<int>(project::secondsAtTicks(project, range->end) * zoom());
    if (right <= left) return;

    g.setColour(markerColour.withAlpha(0.14f));
    g.fillRect(left, rulerHeight(), right - left, getHeight() - rulerHeight());
    g.setColour(markerColour);
    g.fillRect(left, rulerTicksTop_ + rangeLineHeight, right - left, rangeLineHeight);
}

std::optional<project::Ticks> Timeline::tickAtRuler(const project::Project& project, float x, project::GridDivision division) const
{
    const auto seconds = juce::jlimit(0.0, 86400.0, (static_cast<double>(x) - headerWidth) / zoom());
    if (const auto ticks = project::ticksAtSeconds(project, seconds))
        return project::snapTimelineTicks(project, *ticks, division, zoom());
    return {};
}

std::optional<project::Ticks> Timeline::tempoPointAtRuler(const project::Project& project, project::Ticks cursor, float x) const
{
    constexpr double tempoHitRadius = 4.0;
    const auto distanceFromClick = [&](const project::TempoPoint& tempo) {
        const auto tempoX = headerWidth + project::secondsAtTicks(project, tempo.position) * zoom();
        return std::abs(tempoX - x);
    };

    const auto& tempos = project.tempoMap;
    auto closest = std::ranges::lower_bound(tempos, cursor, {}, &project::TempoPoint::position);
    if (closest != tempos.begin()) {
        const auto previous = std::prev(closest);
        if (closest == tempos.end() || distanceFromClick(*previous) < distanceFromClick(*closest)) closest = previous;
    }

    if (closest != tempos.end() && distanceFromClick(*closest) <= tempoHitRadius) return closest->position;
    return {};
}

void Timeline::paintTimeGrid(juce::Graphics& g, const project::Project& project) const
{
    const auto visible = g.getClipBounds();
    const auto from = tickAtRuler(project, static_cast<float>(visible.getX()), project::GridDivision::off);
    const auto to = tickAtRuler(project, static_cast<float>(visible.getRight()), project::GridDivision::off);
    if (!from || !to) return;

    const auto xAt = [&](project::Ticks tick) {
        return headerWidth + static_cast<int>(project::secondsAtTicks(project, tick) * zoom());
    };
    constexpr float barTickHeight = 14.0f, beatTickHeight = 9.0f, subdivisionTickHeight = 5.0f;
    constexpr int minimumTickSpacing = 8;
    const auto tickBottom = static_cast<float>(rulerHeight() - 1);
    const auto tickColour = secondary.withAlpha(0.55f);
    const auto subdivisionGridColour = grid.withMultipliedAlpha(0.55f);
    const auto gridChoice = controller_.gridDivision();

    for (auto bar = project::barAt(project, *from); bar && bar->start <= *to;) {
        if (bar->start.value > std::numeric_limits<std::int64_t>::max() - bar->length.value) break;
        const auto startX = xAt(bar->start);
        const auto end = project::Ticks { bar->start.value + bar->length.value };
        const auto endX = xAt(end);

        g.setColour(grid);
        g.drawVerticalLine(startX, 0, static_cast<float>(getHeight()));
        g.setColour(secondary);
        g.drawVerticalLine(startX, tickBottom - barTickHeight, tickBottom);
        g.drawText(juce::String(static_cast<juce::int64>(project::barNumber(project, *bar))), startX + 6, 0,
            std::max(0, endX - startX - 8), barLabelHeight, juce::Justification::centredLeft);

        const auto meter = std::prev(std::ranges::upper_bound(project.timeSignatures, bar->start, {}, &project::TimeSignature::position));
        const auto beatLength = bar->length.value / meter->numerator;
        g.setColour(tickColour);
        auto lastBeatX = startX;
        for (auto offset = beatLength; offset < bar->length.value; offset += beatLength) {
            const auto x = xAt({ bar->start.value + offset });
            if (x - lastBeatX < minimumTickSpacing || endX - x < minimumTickSpacing) continue;

            g.drawVerticalLine(x, tickBottom - beatTickHeight, tickBottom);
            lastBeatX = x;
        }

        const auto division = project::timelineGridDivision(project, *bar, gridChoice, zoom());
        const auto subdivision = division == project::GridDivision::bar
            ? 0 : project::gridStep(project, division).value_or(project::Ticks {}).value;
        if (subdivision > 0) {
            auto lastX = startX;
            for (auto offset = subdivision; offset < bar->length.value; offset += subdivision) {
                const auto x = xAt({ bar->start.value + offset });
                if (x - lastX < minimumTickSpacing || endX - x < minimumTickSpacing) continue;

                g.setColour(subdivisionGridColour);
                g.drawVerticalLine(x, static_cast<float>(rulerHeight()), static_cast<float>(getHeight()));
                if (offset % beatLength != 0) {
                    g.setColour(tickColour);
                    g.drawVerticalLine(x, tickBottom - subdivisionTickHeight, tickBottom);
                }
                lastX = x;
            }
        }
        bar = project::barAt(project, end);
    }
}

juce::Rectangle<int> Timeline::projectStartHandleBounds() const
{
    return { headerWidth - 15, 0, 15, barLabelHeight };
}

bool Timeline::canExtendProjectStart() const
{
    return !controller_.playing() && !controller_.busy() && !controller_.inputActive()
        && !controller_.automationRecording() && !controller_.editingLocked();
}

void Timeline::beginProjectStartDrag(float x)
{
    if (!canExtendProjectStart()) return;

    const auto source = controller_.snapshot();
    const auto& project = *source.project;
    const auto bar = project::barAt(project, {});
    if (!bar) return;

    const auto beats = static_cast<double>(bar->length.value) / project.ticksPerQuarter;
    const auto barSeconds = beats * 60.0 / project.tempoMap.front().bpm;
    const auto available = std::floor((86400.0 - project::projectEndSeconds(project)) / barSeconds);
    if (barSeconds > 0 && available >= 1)
        projectStartDrag_ = ProjectStartDrag { source, x, zoom() * barSeconds,
            static_cast<int>(std::min(available, static_cast<double>(std::numeric_limits<int>::max()))) };
}

void Timeline::previewProjectStartDrag(float x)
{
    auto& drag = *projectStartDrag_;
    const auto requested = std::ceil((drag.originX - x) / drag.pixelsPerBar);
    drag.addedBars = static_cast<int>(std::clamp(requested, 0.0, static_cast<double>(drag.maximumBars)));
    repaint();
}

void Timeline::paintProjectStartHandle(juce::Graphics& g, const project::Project& project) const
{
    const auto bounds = projectStartHandleBounds().reduced(2, 4).toFloat();
    juce::Path flag;
    flag.addTriangle(bounds.getX(), bounds.getY(), bounds.getRight(), bounds.getY(), bounds.getRight(), bounds.getBottom());
    g.setColour(projectStartDrag_ ? accent : secondary);
    g.fillPath(flag);

    if (projectStartDrag_ && projectStartDrag_->addedBars > 0) {
        const auto first = project::barAt(project, {});
        const auto number = first ? project::barNumber(project, *first) : 1;
        g.drawText(juce::String::fromUTF8("곡 시작 ") + juce::String(static_cast<juce::int64>(number - projectStartDrag_->addedBars)),
            projectStartHandleBounds().translated(-100, 0).withWidth(95), juce::Justification::centredRight);
    }
}

int Timeline::playheadPixel(double seconds) const
{
    return headerWidth + static_cast<int>(seconds * zoom());
}

juce::Rectangle<float> Timeline::playheadHandleBounds(int pixel) const
{
    constexpr float halfWidth = 7.0f;
    const auto top = static_cast<float>(rulerTicksTop_ + 2);
    return { static_cast<float>(pixel) + 0.5f - halfWidth, top, 2.0f * halfWidth, rulerHeight() - top };
}

void Timeline::paintPlayhead(juce::Graphics& g) const
{
    const auto pixel = playheadPixel(controller_.positionSeconds());
    const auto bounds = playheadHandleBounds(pixel);
    const auto left = bounds.getX(), right = bounds.getRight();
    const auto x = bounds.getCentreX(), top = bounds.getY(), tip = bounds.getBottom();
    constexpr float corner = 2.0f, tipHeight = 6.0f;

    juce::Path handle;
    handle.startNewSubPath(left + corner, top);
    handle.lineTo(right - corner, top);
    handle.quadraticTo(right, top, right, top + corner);
    handle.lineTo(right, tip - tipHeight);
    handle.lineTo(x, tip);
    handle.lineTo(left, tip - tipHeight);
    handle.lineTo(left, top + corner);
    handle.quadraticTo(left, top, left + corner, top);
    handle.closeSubPath();

    g.setColour(secondary.interpolatedWith(background, 0.38f));
    g.fillPath(handle);
    g.setColour(secondary);
    g.strokePath(handle, juce::PathStrokeType(1.0f));
    g.setColour(text);
    g.drawVerticalLine(pixel, top + 3.0f, tip - 4.0f);
    g.drawVerticalLine(pixel, tip, static_cast<float>(getHeight()));
}

void Timeline::paint(juce::Graphics& g)
{
    g.fillAll(background);
    const auto& project = *controller_.snapshot().project;
    const auto visible = g.getClipBounds();
    g.setColour(surface);
    g.fillRect(0, 0, headerWidth, getHeight());
    g.fillRect(0, 0, getWidth(), rulerHeight());
    g.setColour(sidebar);
    g.fillRect(headerWidth, rulerTicksTop_, getWidth() - headerWidth, rulerTicksHeight);
    g.setColour(grid);
    g.drawHorizontalLine(rulerHeight() - 1, static_cast<float>(headerWidth), static_cast<float>(getWidth()));

    paintPlaybackLoop(g, project);
    paintSongRange(g, project);
    g.setFont(juce::FontOptions(12.0f));
    g.setColour(secondary);
    g.drawText(juce::String::fromUTF8("트랙"), 20, 0, headerWidth - 28, barLabelHeight, juce::Justification::centredLeft);
    paintTimeGrid(g, project);
    paintProjectStartHandle(g, project);

    for (const auto& [id, marker] : project.markers) {
        (void)id;
        const auto seconds = project::secondsAtTicks(project, marker.position);
        if (seconds > 86400.0) continue;

        const int x = headerWidth + static_cast<int>(seconds * zoom());
        if (x < visible.getX() - 140 || x > visible.getRight()) continue;

        g.setColour(workspaceColours::markerColour);
        g.fillRect(x, barLabelHeight + 1, 2, markerLabelHeight - 2);
        g.drawText(juce::String(marker.name), x + 5, barLabelHeight, 135, markerLabelHeight, juce::Justification::centredLeft, true);
    }

    for (std::size_t index = 0; index < rows_.size(); ++index) {
        const int y = rowTop(index);
        const int trackHeight = rowHeight(index);
        if (y + trackHeight < visible.getY() || y > visible.getBottom()) continue;
        const auto& row = rows_[index];
        if (row.folder) {
            g.setColour(raised.withAlpha(0.88f));
            g.fillRect(0, y, getWidth(), trackHeight);
            g.setColour(grid);
            g.drawHorizontalLine(y + trackHeight, 0, static_cast<float>(getWidth()));
            continue;
        }
        const auto& trackId = row.id;
        const auto& track = project.tracks.at(trackId);
        const auto colour = trackColourOf(project, trackId);
        g.setColour(selectedTrack_ == trackId ? colour.interpolatedWith(surface, 0.63f) : surface);
        g.fillRect(0, y, headerWidth, trackHeight);
        g.setColour(grid); g.drawHorizontalLine(y + trackHeight, 0, static_cast<float>(getWidth()));
        g.setColour(colour);
        g.fillRect(0, y + 1, 4, trackHeight - 2);
        const auto paintMidi = [&](const project::Id& id, const project::MidiClip& stored, bool comp) {
            const auto& clip = clipForPaint(id, stored);
            if (clip.trackId != trackId) return;
            const auto bounds = clipBounds(project, clip);
            if (!bounds.intersects(visible)) return;
            juce::Graphics::ScopedSaveState scoped(g); g.reduceClipRegion(bounds);
            paintClipSurface(g, bounds, colour, selected_.contains(id));
            g.setColour(background);
            g.setFont(juce::FontOptions(11.0f, juce::Font::bold));
            const auto& notes = project.patterns.at(clip.patternId).notes;
            auto label = juce::String::fromUTF8(comp ? "컴프 · " : "MIDI · ") + juce::String(static_cast<int>(notes.size()))
                + juce::String::fromUTF8(" 노트");
            if (clip.loop) label += juce::String::fromUTF8(" · 반복");
            g.drawText(label, bounds.reduced(8, 0).withHeight(21), juce::Justification::centredLeft);

            project::visitClipWindows(clip.length, clip.loop, [&](const project::ClipWindow<project::Ticks>& window) {
                const auto start = clip.position.value + window.playback.value;
                const auto startSeconds = project::secondsAtTicks(project, { start });
                const auto startX = headerWidth + static_cast<int>(startSeconds * zoom());
                if (startX >= visible.getRight()) return;

                const auto endX = headerWidth + static_cast<int>(project::secondsAtTicks(project, { start + window.length.value }) * zoom());
                if (endX < visible.getX()) return;

                g.setColour(colour);
                if (window.playback.value > 0) g.drawVerticalLine(startX, static_cast<float>(bounds.getY() + 21), static_cast<float>(bounds.getBottom()));
                const auto source = clip.sourceOffset.value + window.source.value;
                for (const auto& entry : notes) {
                    const auto& note = entry.second;
                    const auto begin = std::max(note.position.value, source);
                    const auto finish = std::min(note.position.value + note.length.value, source + window.length.value);
                    if (begin >= finish) continue;

                    const auto left = project::secondsAtTicks(project, { start + (begin - source) });
                    const auto right = project::secondsAtTicks(project, { start + (finish - source) });
                    g.fillRect(headerWidth + static_cast<int>(left * zoom()), bounds.getBottom() - 6 - note.pitch * std::max(4, bounds.getHeight() - 30) / 127,
                        std::max(2, static_cast<int>((right - left) * zoom())), 3);
                }
            });
        };
        for (const auto& [id, clip] : project.midiClips) paintMidi(id, clip, false);
        for (const auto& [id, clip] : comp_.midi) paintMidi(id, clip, true);

        const auto paintAudio = [&](const project::Id& id, const project::AudioClip& stored, bool comp) {
            const auto& clip = clipForPaint(id, stored);
            if (clip.trackId != trackId) return;
            const auto& asset = project.assets.at(clip.assetHash);
            const auto start = project::secondsAtTicks(project, clip.position);
            const auto end = project::audioClipSecondsAtSample(project, clip, clip.playbackLength().value);
            const auto bounds = clipBounds(clip.trackId, start, end - start);
            if (!bounds.intersects(visible)) return;
            paintClipSurface(g, bounds, colour, selected_.contains(id));
            g.setColour(background);
            g.setFont(juce::FontOptions(11.0f, juce::Font::bold));
            auto label = comp ? juce::String::fromUTF8("컴프") : juce::String(track.name);
            if (clip.loop) label += juce::String::fromUTF8(" · 반복");
            if (clip.sourceBpm) label += juce::String::fromUTF8(" · ") + juce::String(*clip.sourceBpm) + " BPM";
            if (!clip.warp.empty()) label += juce::String::fromUTF8(" · Warp");
            if (clip.transposeSemitones != 0) {
                label += juce::String::fromUTF8(" · ");
                if (clip.transposeSemitones > 0) label += "+";
                label += juce::String(clip.transposeSemitones) + " st";
            }
            g.drawText(label, bounds.reduced(16, 0).withHeight(21), juce::Justification::centredLeft);
            g.setColour(colour);
            const auto wave = bounds.reduced(3).withTrimmedTop(24);
            const auto drawn = wave.getIntersection(visible);
            if (!drawn.isEmpty()) {
                const auto pixelFor = [&](double time) {
                    return wave.getX() + static_cast<int>(std::round(wave.getWidth() * (time - start) / (end - start)));
                };
                project::visitClipWindows(clip.sourceLength, clip.loop, [&](const project::ClipWindow<project::Samples>& window) {
                    const auto spanStart = project::audioClipSecondsAtSample(project, clip, window.playback.value);
                    const auto spanEnd = project::audioClipSecondsAtSample(project, clip, window.playback.value + window.length.value);
                    const auto spanX = pixelFor(spanStart);
                    auto first = std::max(drawn.getX(), spanX);
                    const auto last = std::min(drawn.getRight(), pixelFor(spanEnd));
                    if (first >= last) return;

                    const auto sourceTime = [&](int x) {
                        const auto time = start + (end - start) * (x - wave.getX()) / wave.getWidth();
                        const auto sample = std::clamp(project::audioClipSampleAtSeconds(project, clip, time) - window.playback.value,
                            0.0L, static_cast<long double>(window.length.value));
                        return static_cast<double>((clip.sourceOffset.value + window.source.value + sample) / asset.sampleRateHz);
                    };
                    const auto draw = [&](int left, int right) {
                        thumbnail(clip.assetHash).drawChannels(g, drawn.withX(left).withWidth(right - left),
                            sourceTime(left), sourceTime(right), 1.0f);
                    };
                    std::vector<int> boundaries, warpPixels;
                    if (clip.sourceBpm || !clip.warp.empty()) {
                        for (const auto& tempo : project.tempoMap) {
                            const auto boundary = project::secondsAtTicks(project, tempo.position);
                            if (boundary >= spanEnd) break;
                            if (boundary > spanStart) boundaries.push_back(pixelFor(boundary));
                        }
                    }
                    const auto windowStart = clip.sourceOffset.value + window.source.value;
                    for (const auto& anchor : clip.warp) {
                        const auto relative = anchor.source.value - windowStart;
                        if (relative <= 0 || relative >= window.length.value) continue;
                        const auto time = project::audioClipSecondsAtSample(project, clip, window.playback.value + relative);
                        const auto pixel = pixelFor(time);
                        boundaries.push_back(pixel);
                        if (pixel >= first && pixel < last) warpPixels.push_back(pixel);
                    }
                    std::ranges::sort(boundaries);
                    for (const auto pixel : boundaries) {
                        if (pixel <= first || pixel >= last) continue;
                        draw(first, pixel);
                        first = pixel;
                    }
                    draw(first, last);
                    constexpr float warpDashes[] { 3.0f, 2.0f };
                    for (const auto pixel : warpPixels) {
                        g.drawDashedLine({ static_cast<float>(pixel), static_cast<float>(wave.getY()),
                            static_cast<float>(pixel), static_cast<float>(wave.getBottom()) }, warpDashes, 2);
                        g.fillRect(pixel - 2, wave.getY(), 5, 3);
                    }
                    if (window.playback.value > 0 && spanX >= drawn.getX())
                        g.drawVerticalLine(spanX, static_cast<float>(wave.getY()), static_cast<float>(wave.getBottom()));
                });
            }
            const auto fadeIn = static_cast<float>((project::audioClipSecondsAtSample(project, clip, clip.fadeIn.value) - start) * zoom());
            const auto fadeOutAt = project::audioClipSecondsAtSample(project, clip, clip.playbackLength().value - clip.fadeOut.value);
            const auto fadeOut = static_cast<float>((end - fadeOutAt) * zoom());
            g.setColour(colour.withAlpha(0.75f));
            const auto waveTop = static_cast<float>(bounds.getY() + 21);
            if (fadeIn > 0) g.drawLine(static_cast<float>(bounds.getX()), static_cast<float>(bounds.getBottom()),
                static_cast<float>(bounds.getX()) + fadeIn, waveTop, 1.5f);
            if (fadeOut > 0) g.drawLine(static_cast<float>(bounds.getRight()) - fadeOut, waveTop,
                static_cast<float>(bounds.getRight()), static_cast<float>(bounds.getBottom()), 1.5f);
            if (selected_.contains(id)) {
                g.fillRect(bounds.getX() + 3, bounds.getCentreY() - 10, 2, 20);
                g.fillRect(bounds.getRight() - 5, bounds.getCentreY() - 10, 2, 20);
                if (!comp && bounds.getWidth() >= 32) {
                    g.setColour(background);
                    g.fillEllipse(static_cast<float>(bounds.getX() + 9), static_cast<float>(bounds.getY() + 5), 6.0f, 6.0f);
                    g.fillEllipse(static_cast<float>(bounds.getRight() - 15), static_cast<float>(bounds.getY() + 5), 6.0f, 6.0f);
                }
            }
        };
        for (const auto& [id, clip] : project.audioClips) paintAudio(id, clip, false);
        for (const auto& [id, clip] : comp_.audio) paintAudio(id, clip, true);
    }
    if (automationTrack_) {
        const auto y = rowTop(*automationTrack_) + rowHeight(*automationTrack_);
        g.setColour(workspaceColours::secondary);
        g.setFont(juce::FontOptions(12.0f));
        g.drawText(juce::String::fromUTF8("자동화 레인"), 25, y, headerWidth - 35, automationHeight, juce::Justification::centredLeft);
        g.setColour(grid);
        g.drawHorizontalLine(y + automationHeight, 0, static_cast<float>(getWidth()));
    }
    const auto markColour = [](char letter) { return letter == 'A' ? gitAdded : gitModified; };
    for (std::size_t index = 0; index < rows_.size(); ++index) {
        const auto found = changeMarks_.tracks.find(rows_[index].id);
        if (found == changeMarks_.tracks.end()) continue;
        g.setColour(markColour(found->second));
        g.fillRect(headerWidth - 4, rowTop(index) + 3, 3, rowHeight(index) - 6);
    }
    const auto markClip = [&](const project::Id& id, juce::Rectangle<int> bounds) {
        const auto found = changeMarks_.clips.find(id);
        if (found == changeMarks_.clips.end() || !bounds.intersects(visible)) return;
        g.setColour(markColour(found->second));
        juce::Path corner;
        const auto x = static_cast<float>(bounds.getX()), y = static_cast<float>(bounds.getY());
        corner.addTriangle(x, y, x + 10.0f, y, x, y + 10.0f);
        g.fillPath(corner);
        g.fillRect(bounds.getX(), bounds.getY(), 2, bounds.getHeight());
    };
    for (const auto& [id, clip] : project.audioClips) markClip(id, clipBounds(project, clip));
    for (const auto& [id, clip] : project.midiClips) markClip(id, clipBounds(project, clip));
    for (const auto& [trackId, position] : changeMarks_.deleted) {
        const auto row = rowFor(trackId);
        if (!row) continue;

        const auto index = *row;
        const auto x = static_cast<float>(headerWidth) + static_cast<float>(project::secondsAtTicks(project, position) * zoom());
        const auto y = static_cast<float>(rowTop(index) + rowHeight(index) / 2);
        juce::Path marker;
        marker.addTriangle(x - 5.0f, y - 5.0f, x - 5.0f, y + 5.0f, x + 3.0f, y);
        g.setColour(gitDeleted);
        g.fillPath(marker);
    }

    if (dropPoint_) {
        if (const auto placement = importPlacement(*dropPoint_)) {
            const auto row = trackRowAt(dropPoint_->y);
            const bool existing = !placement->track.empty() && row.has_value();
            const auto top = existing ? rowTop(*row) : rowTop(rows_.size());
            const auto height = existing ? rowHeight(*row) : 40;
            const auto x = headerWidth + static_cast<int>(project::secondsAtTicks(project, placement->position) * zoom());
            g.setColour(accent.withAlpha(0.12f));
            g.fillRect(headerWidth, top, getWidth() - headerWidth, height);
            g.setColour(accent);
            g.fillRect(x - 1, rulerHeight(), 2, getHeight() - rulerHeight());

            const auto label = existing ? juce::String::fromUTF8(project.tracks.at(placement->track).name.c_str())
                                        : juce::String::fromUTF8("새 오디오 트랙");
            const auto bounds = juce::Rectangle<int>(x + 4, dropPoint_->y + 8, 124, 22).constrainedWithin(visible);
            g.setColour(raised);
            g.fillRoundedRectangle(bounds.toFloat(), 3.0f);
            g.setColour(accent);
            g.setFont(labelFont());
            g.drawText(label, bounds.reduced(5, 0), juce::Justification::centredLeft);
        }
    }
    paintPlayhead(g);
}

void Timeline::showTempoEditor(project::Ticks position)
{
    showTempoEditor(position, controller_.snapshot());
}

void Timeline::showTempoEditor(project::Ticks position, const project::ProjectSnapshot& source)
{
    const auto& map = source.project->tempoMap;
    const auto current = std::ranges::upper_bound(map, position, {}, &project::TempoPoint::position);
    const auto bpm = std::prev(current)->bpm;
    auto dialog = std::make_shared<juce::AlertWindow>(juce::String::fromUTF8("템포"), "20~300 BPM",
        juce::MessageBoxIconType::NoIcon, this);
    dialog->addTextEditor("bpm", juce::String(bpm), "BPM");
    dialog->getTextEditor("bpm")->setInputRestrictions(12, "0123456789.");
    dialog->addButton(juce::String::fromUTF8("적용"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    dialog->addButton(juce::String::fromUTF8("취소"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    dialog->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe = juce::Component::SafePointer(this), dialog, source, position](int result) {
            if (!safe || result != 1) return;

            const auto input = dialog->getTextEditorContents("bpm").trim();
            const auto bpm = input.removeCharacters(".").isEmpty() || input.indexOfChar('.') != input.lastIndexOfChar('.')
                ? std::numeric_limits<double>::quiet_NaN() : input.getDoubleValue();
            safe->controller_.editTempo(bpm, source, position);
        }));
}

void Timeline::nameSongSection(project::Ticks position, const project::ProjectSnapshot& source)
{
    const auto found = std::ranges::find_if(source.project->markers, [&](const auto& entry) {
        return entry.second.position == position;
    });
    const bool existing = found != source.project->markers.end();
    const auto id = existing ? found->first : juce::Uuid().toString().toStdString();
    const auto name = existing ? juce::String::fromUTF8(found->second.name.c_str()) : juce::String {};
    auto* dialog = new juce::AlertWindow(juce::String::fromUTF8("곡 구간 이름"), {}, juce::MessageBoxIconType::NoIcon, getTopLevelComponent());
    dialog->addTextEditor("section-name", name, juce::String::fromUTF8("인트로, 벌스, 코러스 등"));
    dialog->addButton(juce::String::fromUTF8("적용"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    dialog->addButton(juce::String::fromUTF8("취소"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    dialog->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe = juce::Component::SafePointer(this), dialog, source, id, position, existing](int choice) {
            if (!safe || choice != 1) return;

            const auto label = dialog->getTextEditorContents("section-name").trim().toStdString();
            safe->controller_.applyClipCommands(project::Apply { { project::Put<project::TimelineMarker> {
                id, { label, position }, existing ? project::PutMode::replace : project::PutMode::create
            } } }, source);
        }), true);
}

void Timeline::editSongForm(project::SongFormEdit edit, const project::ProjectSnapshot& source)
{
    const auto newId = [] { return juce::Uuid().toString().toStdString(); };
    if (!controller_.applyClipCommands(project::planSongFormEdit(*source.project, edit, newId), source)) return;

    const auto length = edit.range.end.value - edit.range.begin.value;
    switch (edit.action) {
    case project::SongFormAction::insert:
        break;
    case project::SongFormAction::remove:
        songRange_.reset();
        break;
    case project::SongFormAction::duplicate:
        songRange_ = project::TakeRange { edit.range.end, { edit.range.end.value + length } };
        break;
    case project::SongFormAction::move: {
        const auto begin = edit.destination < edit.range.begin ? edit.destination.value : edit.destination.value - length;
        songRange_ = project::TakeRange { { begin }, { begin + length } };
        break;
    }
    }
    repaint();
}

juce::PopupMenu Timeline::songFormMenu(project::Ticks atBar, const project::ProjectSnapshot& source)
{
    const auto& project = *source.project;
    const auto safe = juce::Component::SafePointer(this);
    juce::PopupMenu menu;
    menu.addItem(juce::String::fromUTF8("이 마디에 구간 이름…"), [safe, atBar, source] {
        if (safe) safe->nameSongSection(atBar, source);
    });
    const auto isSection = std::ranges::any_of(project.markers, [&](const auto& entry) {
        return entry.second.position == atBar;
    });
    if (isSection) {
        const auto nextMarker = std::ranges::min_element(project.markers, {}, [&](const auto& entry) {
            return entry.second.position > atBar ? entry.second.position.value : std::numeric_limits<std::int64_t>::max();
        });
        const bool hasNext = nextMarker != project.markers.end() && nextMarker->second.position > atBar;
        const auto end = hasNext ? nextMarker->second.position : project::ticksAtSeconds(project, project::projectEndSeconds(project)).value_or(atBar);
        const auto bar = project::barAt(project, std::max(atBar, end));
        if (bar) {
            const auto boundary = end > atBar && end == bar->start ? end : project::Ticks { bar->start.value + bar->length.value };
            menu.addItem(juce::String::fromUTF8("이름 붙인 구간 선택"), [safe, atBar, boundary, source] {
                if (!safe) return;
                const auto current = safe->controller_.snapshot();
                if (current.project != source.project || current.generation != source.generation) return;

                safe->songRange_ = project::TakeRange { atBar, boundary };
                safe->repaint();
            });
        }
    }
    menu.addSeparator();
    if (!songRange_) {
        menu.addItem(juce::String::fromUTF8("Option/Alt를 누른 채 시간 눈금 드래그"), false, false, [] {});
        return menu;
    }

    const auto range = *songRange_;
    const auto edit = [safe, source, range, atBar](project::SongFormAction action) {
        if (safe) safe->editSongForm({ action, range, atBar }, source);
    };
    menu.addItem(juce::String::fromUTF8("선택 범위에 빈 마디 삽입"), [edit] { edit(project::SongFormAction::insert); });
    menu.addItem(juce::String::fromUTF8("선택 구간 바로 뒤에 복제"), [edit] { edit(project::SongFormAction::duplicate); });
    menu.addItem(juce::String::fromUTF8("선택 구간 삭제 후 당기기"), [edit] { edit(project::SongFormAction::remove); });
    menu.addItem(juce::String::fromUTF8("선택 구간을 이 마디 경계로 이동"), atBar < range.begin || atBar > range.end, false,
        [edit] { edit(project::SongFormAction::move); });
    menu.addItem(juce::String::fromUTF8("구간 선택 해제"), [safe] {
        if (!safe) return;

        safe->songRange_.reset();
        safe->repaint();
    });
    return menu;
}

void Timeline::showTimeMenu(const juce::MouseEvent& event, const project::ProjectSnapshot& source)
{
    const auto& model = *source.project;
    const auto cursor = tickAtRuler(model, event.position.x, project::GridDivision::off);
    if (!cursor) return;

    const auto meterPosition = project::snapTimelineTicks(model, *cursor, project::GridDivision::bar);
    const auto bar = project::barAt(model, meterPosition);
    if (!bar) return;

    const auto snappedPosition = controller_.snapArrangementPosition(model, *cursor);
    const auto tempoPosition = tempoPointAtRuler(model, *cursor, event.position.x).value_or(snappedPosition);
    const auto tempo = std::ranges::find(model.tempoMap, tempoPosition, &project::TempoPoint::position);
    const auto meter = std::ranges::find(model.timeSignatures, meterPosition, &project::TimeSignature::position);
    const bool available = !controller_.busy() && !controller_.inputActive() && !controller_.editingLocked();
    const auto safe = juce::Component::SafePointer(this);
    juce::PopupMenu menu;
    menu.addItem(juce::String::fromUTF8(tempo == model.tempoMap.end() ? "BPM 추가…" : "BPM 변경…"),
        available, false, [safe, source, tempoPosition] { if (safe) safe->showTempoEditor(tempoPosition, source); });

    const auto signatures = makeMeterMenu(*this, controller_, source, meterPosition, available);
    menu.addSubMenu(juce::String(static_cast<juce::int64>(project::barNumber(model, *bar)))
        + juce::String::fromUTF8("마디 박자표"), signatures, available);
    if (tempoPosition.value > 0 && tempo != model.tempoMap.end()) {
        menu.addItem(juce::String::fromUTF8("BPM 제거"), available, false, [safe, source, tempoPosition] {
            if (safe) safe->controller_.removeTimePoint(project::TimeMapKind::tempo, tempoPosition, source);
        });
    }
    if (meterPosition.value > 0 && meter != model.timeSignatures.end()) {
        menu.addItem(juce::String::fromUTF8("박자표 제거"), available, false, [safe, source, meterPosition] {
            if (safe) safe->controller_.removeTimePoint(project::TimeMapKind::meter, meterPosition, source);
        });
    }

    menu.addSeparator();
    menu.addSubMenu(juce::String::fromUTF8("곡 구간·전체 트랙 시간"), songFormMenu(meterPosition, source), available);
    menu.addItem(juce::String::fromUTF8("여기에 마커 추가"), available, false, [safe, snappedPosition] {
        if (!safe) return;
        const auto current = safe->controller_.snapshot();
        const auto name = juce::String::fromUTF8("마커 ") + juce::String(static_cast<int>(current.project->markers.size()) + 1);
        safe->controller_.execute(project::Apply { { project::Put<project::TimelineMarker> {
            juce::Uuid().toString().toStdString(), { name.toStdString(), snappedPosition } } } });
    });
    menu.addItem(juce::String::fromUTF8("여기로 재생 위치 이동"), !controller_.inputActive(), false, [safe, snappedPosition] {
        if (safe) safe->controller_.seek(project::secondsAtTicks(*safe->controller_.snapshot().project, snappedPosition));
    });
    menu.addItem(juce::String::fromUTF8("루프 켜기·끄기"), available, false, [safe] {
        if (safe) safe->controller_.togglePlaybackLoop();
    });

    const auto screen = event.getScreenPosition();
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea({ screen.x, screen.y, 1, 1 }));
}

void Timeline::mouseDoubleClick(const juce::MouseEvent& event)
{
    if (!event.mods.isLeftButtonDown() || controller_.inputActive()) return;
    const auto source = controller_.snapshot();
    if (onMidiEdit)
        if (const auto* hit = clipAt(*source.project, source.project->midiClips, event.getPosition())) onMidiEdit(hit->first);
}

void Timeline::mouseDown(const juce::MouseEvent& event)
{
    const bool popup = event.mods.isPopupMenu();
    if (!event.mods.isLeftButtonDown() && !popup) return;

    if (!popup && !event.mods.isShiftDown() && !event.mods.isAltDown() && event.y < rulerHeight()) {
        const auto seconds = controller_.positionSeconds();
        if (projectStartHandleBounds().contains(event.getPosition())) {
            beginProjectStartDrag(event.position.x);
            repaint();
            return;
        }
        if (playheadHandleBounds(playheadPixel(seconds)).contains(event.position)) {
            playheadGrabOffset_ = event.position.x - (headerWidth + seconds * zoom());
            if (playheadPixel(seconds) == headerWidth) beginProjectStartDrag(event.position.x);
            return;
        }
    }

    if (isShowing()) grabKeyboardFocus();
    const auto source = controller_.snapshot();
    const auto& project = *source.project;
    if (popup && event.x < headerWidth && event.y >= rulerHeight()) {
        const auto row = trackRowAt(event.y);
        if (row) {
            const auto screen = event.getScreenPosition();
            showTrackMenu(rows_[*row].id, { screen.x, screen.y, 1, 1 });
            return;
        }
    }
    if (!popup && event.x < headerWidth) {
        if (const auto row = trackRowAt(event.y)) selectTrack(rows_[*row].id);
        if (event.y >= rulerHeight()) return;
    }
    if (event.y < rulerHeight()) {
        if (event.x < headerWidth) return;
        if (popup) {
            showTimeMenu(event, source);
        } else if (event.y < barLabelHeight || event.mods.isShiftDown() || event.mods.isAltDown()) {
            const bool songForm = event.mods.isAltDown();
            const bool seekOnClick = !songForm && !event.mods.isShiftDown();
            const auto division = songForm ? project::GridDivision::bar : controller_.gridDivision();
            if (const auto position = tickAtRuler(project, event.position.x, division))
                loopGesture_ = LoopGesture { source, *position, *position, division, songForm, seekOnClick };
        }
        return;
    }

    const auto beginDrag = [&](const auto* hit) {
        if (!hit) return false;

        auto selection = selected_;
        const auto linked = project::linkedClips(project, hit->first);
        if (event.mods.isShiftDown() && !popup) {
            if (selection.contains(hit->first)) {
                for (const auto& id : linked) selection.erase(id);
                selectClips(std::move(selection), primary_);
                return true;
            }
        } else if (!selection.contains(hit->first)) {
            selection.clear();
        }
        selection.insert(linked.begin(), linked.end());

        const auto bounds = clipBounds(project, hit->second);
        const auto left = event.x - bounds.getX();
        const auto right = bounds.getRight() - event.x;
        const bool fadeHandle = std::holds_alternative<project::AudioClip>(TimelineClip { hit->second })
            && bounds.getWidth() >= 32 && event.y - bounds.getY() <= 13;
        const auto mode = left < 8 ? DragMode::trimLeft : right < 8 ? DragMode::trimRight
            : fadeHandle && left < 16 ? DragMode::fadeIn : fadeHandle && right < 16 ? DragMode::fadeOut : DragMode::move;
        if (mode != DragMode::move && !popup) selection = linked;
        selectClips(std::move(selection), hit->first);
        if (!popup) {
            gesture_ = Gesture { source, hit->first, hit->second, mode,
                event.position.x, controller_.gridDivision(), selected_, {}, linked.size() > 1, {} };
        }
        return true;
    };

    const bool hit = beginDrag(clipAt(project, project.audioClips, event.getPosition()))
        || beginDrag(clipAt(project, project.midiClips, event.getPosition()));
    if (popup) showEditMenu(event.getScreenPosition());
    else if (!hit && !event.mods.isShiftDown()) {
        if (const auto row = trackRowAt(event.y)) selectTrack(rows_[*row].id);
        selectClips({});
    }
}

void Timeline::previewMove(Gesture& gesture, const juce::MouseEvent& event, double delta)
{
    const auto& project = *gesture.source.project;
    const auto clipAtId = [&](const project::Id& id) -> TimelineClip {
        const auto audio = project.audioClips.find(id);
        if (audio != project.audioClips.end()) return audio->second;
        return project.midiClips.at(id);
    };
    const auto anchor = std::visit([](const auto& clip) { return clip.position; }, gesture.original);
    const auto anchorRow = std::visit([&](const auto& clip) { return rowFor(clip.trackId); }, gesture.original);
    const auto seconds = project::secondsAtTicks(project, anchor);
    const auto target = project::ticksAtSeconds(project, juce::jlimit(0.0, 86400.0, seconds + delta));
    if (!target) return;

    auto horizontal = delta == 0.0 ? std::int64_t {} : project::snapTimelineTicks(project, *target, gesture.gridDivision, zoom()).value - anchor.value;
    const auto row = trackRowAt(event.y);
    auto vertical = row && anchorRow && !gesture.keepTrack
        ? static_cast<std::ptrdiff_t>(*row) - static_cast<std::ptrdiff_t>(*anchorRow) : 0;
    for (const auto& id : gesture.moving) {
        std::visit([&](const auto& clip) {
            horizontal = std::max(horizontal, -clip.position.value);
            horizontal = std::min(horizontal, std::numeric_limits<std::int64_t>::max() - clip.position.value);
            if (vertical == 0) return;

            const auto from = rowFor(clip.trackId);
            const auto destination = from ? static_cast<std::ptrdiff_t>(*from) + vertical : -1;
            if (destination < 0 || static_cast<std::size_t>(destination) >= rows_.size()) {
                vertical = 0;
                return;
            }

            const auto& target = rows_[static_cast<std::size_t>(destination)];
            if (target.folder || project.tracks.at(target.id).kind != project.tracks.at(clip.trackId).kind)
                vertical = 0;
        }, clipAtId(id));
    }

    gesture.moved.clear();
    for (const auto& id : gesture.moving) {
        auto clip = clipAtId(id);
        std::visit([&](auto& item) {
            item.position.value += horizontal;
            if (vertical != 0) {
                const auto index = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(*rowFor(item.trackId)) + vertical);
                item.trackId = rows_[index].id;
            }
        }, clip);
        gesture.moved.emplace(id, std::move(clip));
    }
}

void Timeline::mouseDrag(const juce::MouseEvent& event)
{
    if (projectStartDrag_ && event.mouseWasDraggedSinceMouseDown()) {
        previewProjectStartDrag(event.position.x);
        if (projectStartDrag_->addedBars > 0 || !playheadGrabOffset_) return;
    }

    if (playheadGrabOffset_) {
        controller_.seek((event.position.x - headerWidth - *playheadGrabOffset_) / zoom());
        repaint();
        return;
    }

    if (loopGesture_) {
        if (loopGesture_->seekOnClick && !event.mouseWasDraggedSinceMouseDown()) return;

        if (const auto position = tickAtRuler(*loopGesture_->source.project, event.position.x, loopGesture_->gridDivision))
            loopGesture_->current = *position;
        repaint();
        return;
    }

    if (!gesture_) return;
    auto& gesture = *gesture_;
    const auto& project = *gesture.source.project;
    const double delta = juce::jlimit(-86400.0, 86400.0, (event.position.x - gesture.originX) / zoom());
    if (gesture.mode == DragMode::move) {
        previewMove(gesture, event, delta);
        repaint();
        return;
    }

    using Edge = project::ClipEdge;
    const auto edge = gesture.mode == DragMode::trimLeft ? Edge::start : gesture.mode == DragMode::trimRight ? Edge::end
        : gesture.mode == DragMode::fadeIn ? Edge::fadeIn : Edge::fadeOut;
    const auto initial = project::clipEdgeSeconds(project, gesture.clipId, edge);
    if (!initial) return;
    auto target = std::max(0.0, *initial + delta);
    if (delta != 0 && (edge == Edge::start || edge == Edge::end) && gesture.gridDivision != project::GridDivision::off) {
        const auto ticks = project::ticksAtSeconds(project, target);
        if (!ticks) return;
        target = project::secondsAtTicks(project, project::snapTimelineTicks(project, *ticks, gesture.gridDivision, zoom()));
    }

    auto plan = project::editLinkedClipEdge(project, gesture.clipId, edge, target);
    gesture.moved.clear();
    gesture.edgeChange.commands.clear();
    if (auto* apply = std::get_if<project::Apply>(&plan)) {
        gesture.edgeChange = std::move(*apply);
        for (const auto& command : gesture.edgeChange.commands) {
            if (const auto* audio = std::get_if<project::Put<project::AudioClip>>(&command))
                gesture.moved.emplace(audio->id, audio->value);
            else if (const auto* midi = std::get_if<project::Put<project::MidiClip>>(&command))
                gesture.moved.emplace(midi->id, midi->value);
        }
    }
    repaint();
}

void Timeline::mouseUp(const juce::MouseEvent& event)
{
    if (projectStartDrag_) {
        if (event.mouseWasDraggedSinceMouseDown()) previewProjectStartDrag(event.position.x);
        const auto drag = std::exchange(projectStartDrag_, std::nullopt);
        if (drag->addedBars > 0) {
            const bool grabbedPlayhead = std::exchange(playheadGrabOffset_, std::nullopt).has_value();
            const auto newId = [] { return juce::Uuid().toString().toStdString(); };
            if (canExtendProjectStart()
                && controller_.applyClipCommands(project::planPrependBars(*drag->source.project, drag->addedBars, newId), drag->source)
                && grabbedPlayhead)
                controller_.seek(0);
            repaint();
            return;
        }
        if (!playheadGrabOffset_) {
            repaint();
            return;
        }
    }

    if (playheadGrabOffset_) {
        if (event.mouseWasDraggedSinceMouseDown()) mouseDrag(event);
        playheadGrabOffset_.reset();
        return;
    }

    if (loopGesture_) {
        const auto pending = std::exchange(loopGesture_, std::nullopt);
        if (!pending->seekOnClick || !event.mouseWasClicked()) {
            const auto source = controller_.snapshot();
            const auto end = tickAtRuler(*source.project, event.position.x, pending->gridDivision);
            if (end && *end != pending->origin && source.generation == pending->source.generation
                && source.revision == pending->source.revision) {
                const auto begin = std::min(pending->origin, *end);
                const auto stop = std::max(pending->origin, *end);
                if (pending->songForm) songRange_ = project::TakeRange { begin, stop };
                else controller_.setPlaybackLoop(begin, stop, pending->seekOnClick ? std::optional(true) : std::nullopt);
            }
            repaint();
            return;
        }
    }

    if (!gesture_) {
        const juce::Rectangle<int> ruler { headerWidth, 0, getWidth() - headerWidth, rulerHeight() };
        if (event.mods.isLeftButtonDown() && event.mouseWasClicked()
            && ruler.contains(event.getMouseDownPosition()) && ruler.contains(event.getPosition())) {
            controller_.seek((event.position.x - headerWidth) / zoom());
            repaint();
        }
        return;
    }

    const auto gesture = std::move(*gesture_);
    gesture_.reset();
    if (gesture.mode == DragMode::move && !gesture.moved.empty()) {
        std::vector<project::ClipMove> moves;
        for (const auto& [id, clip] : gesture.moved) {
            std::visit([&moves, &clipId = id](const auto& item) {
                moves.push_back({ clipId, item.trackId, item.position });
            }, clip);
        }
        controller_.applyClipCommands(project::planMoveClips(*gesture.source.project, moves), gesture.source);
    } else if (!gesture.edgeChange.commands.empty()) {
        controller_.applyClipCommands(gesture.edgeChange, gesture.source);
    }
    repaint();
}

void Timeline::splitSelected()
{
    if (selected_.empty()) return;

    const auto snapshot = controller_.snapshot();
    if (selected_.size() > 1 && selected_ != project::linkedClips(*snapshot.project, primary_)) return;

    const auto position = project::ticksAtSeconds(*snapshot.project, controller_.positionSeconds());
    if (!position) return;

    const auto newId = [] { return juce::Uuid().toString().toStdString(); };
    controller_.applyClipCommands(project::splitClipsAt(*snapshot.project, selected_, *position, newId), snapshot);
}

void Timeline::deleteSelected()
{
    if (selected_.empty()) return;

    const auto source = controller_.snapshot();
    if (controller_.applyClipCommands(project::planDeleteClips(*source.project, selected_), source))
        selectClips({});
}

void Timeline::navigateTrack(int direction)
{
    const auto current = rowFor(selectedTrack_);
    auto row = current ? static_cast<int>(*current) + direction : direction > 0 ? 0 : static_cast<int>(rows_.size()) - 1;
    for (; row >= 0 && row < static_cast<int>(rows_.size()); row += direction) {
        const auto& entry = rows_[static_cast<std::size_t>(row)];
        if (entry.folder) continue;

        selectTrack(entry.id);
        break;
    }
    updateAccessibleSelection(true);
}

void Timeline::navigateClip(int direction)
{
    if (selectedTrack_.empty()) navigateTrack(1);
    const auto source = controller_.snapshot();
    std::vector<std::pair<project::Ticks, project::Id>> positions;
    const auto collect = [&](const auto& clips) {
        for (const auto& [id, clip] : clips)
            if (clip.trackId == selectedTrack_) positions.emplace_back(clip.position, id);
    };
    collect(source.project->audioClips);
    collect(source.project->midiClips);
    if (positions.empty()) { updateAccessibleSelection(true); return; }

    std::ranges::sort(positions);
    const auto active = std::ranges::find(positions, primary_, &decltype(positions)::value_type::second);
    const auto last = static_cast<std::ptrdiff_t>(positions.size() - 1);
    const auto index = active == positions.end() ? (direction > 0 ? 0 : last)
        : std::clamp<std::ptrdiff_t>(active - positions.begin() + direction, 0, last);
    const auto& id = positions[static_cast<std::size_t>(index)].second;
    selectClips(project::linkedClips(*source.project, id), id);
    updateAccessibleSelection(true);
}

void Timeline::nudgeClips(int direction)
{
    if (selected_.empty() || controller_.inputActive() || controller_.automationRecording() || controller_.editingLocked()) return;
    const auto source = controller_.snapshot();
    const auto& model = *source.project;
    std::vector<project::ClipMove> moves;
    project::Ticks anchor;
    const auto append = [&](const project::Id& id, const auto& clip) {
        moves.push_back({ id, clip.trackId, clip.position });
        if (id == primary_) anchor = clip.position;
    };
    for (const auto& id : selected_) {
        if (const auto audio = model.audioClips.find(id); audio != model.audioClips.end()) append(id, audio->second);
        else if (const auto midi = model.midiClips.find(id); midi != model.midiClips.end()) append(id, midi->second);
    }
    const auto bar = project::barAt(model, anchor);
    if (moves.empty() || !bar) return;

    const auto division = project::timelineGridDivision(model, *bar, controller_.gridDivision(), zoom());
    const auto step = division == project::GridDivision::bar ? bar->length : project::gridStep(model, division).value_or(project::Ticks{});
    auto delta = direction * std::max<std::int64_t>(1, step.value);
    for (const auto& move : moves)
        delta = std::clamp(delta, -move.position.value, std::numeric_limits<std::int64_t>::max() - move.position.value);
    if (delta == 0) return;

    for (auto& move : moves) move.position.value += delta;
    if (controller_.applyClipCommands(project::planMoveClips(model, moves), source)) updateAccessibleSelection(true);
}

void Timeline::updateAccessibleSelection(bool announce)
{
    const auto source = controller_.snapshot();
    const auto& model = *source.project;
    const auto track = model.tracks.find(selectedTrack_);
    if (track == model.tracks.end()) {
        updateAccessibleTitle(*this, juce::String::fromUTF8("오디오·미디 타임라인"));
        return;
    }

    auto title = juce::String::fromUTF8(track->second.name.c_str());
    juce::Rectangle<int> area;
    const auto describe = [&](const auto& clip, const char* kind) {
        title += juce::String::fromUTF8(kind) + juce::String(1.0 + static_cast<double>(clip.position.value) / model.ticksPerQuarter, 3)
            + juce::String::fromUTF8("박");
        area = clipBounds(model, clip);
    };
    if (const auto audio = model.audioClips.find(primary_); audio != model.audioClips.end())
        describe(audio->second, " · 오디오 클립 · ");
    else if (const auto midi = model.midiClips.find(primary_); midi != model.midiClips.end())
        describe(midi->second, " · MIDI 클립 · ");
    else if (const auto row = rowFor(selectedTrack_)) area = { 0, rowTop(*row), headerWidth, rowHeight(*row) };

    updateAccessibleTitle(*this, juce::String::fromUTF8("편곡 · ") + title);
    if (!announce) return;

    juce::AccessibilityHandler::postAnnouncement(title, juce::AccessibilityHandler::AnnouncementPriority::medium);
    if (auto* viewport = findParentComponentOfClass<juce::Viewport>(); viewport && !area.isEmpty()) {
        const auto visible = viewport->getViewArea();
        if (!visible.contains(area.getTopLeft())) viewport->setViewPosition(area.getX(), area.getY());
    }
}

void Timeline::confirmDeleteTrack(const project::Id& id, const project::ProjectSnapshot& source)
{
    if (!source.project->tracks.contains(id) || controller_.busy() || controller_.editingLocked() || controller_.inputActive()) return;

    juce::AlertWindow::showAsync(juce::MessageBoxOptions {}
        .withIconType(juce::MessageBoxIconType::WarningIcon)
        .withTitle(juce::String::fromUTF8("트랙 삭제"))
        .withMessage(juce::String::fromUTF8("트랙의 클립과 장치, 연결을 함께 삭제합니다. 실행 취소로 복원할 수 있습니다."))
        .withButton(juce::String::fromUTF8("삭제")).withButton(juce::String::fromUTF8("취소")),
        [safe = juce::Component::SafePointer(this), source, id](int result) {
            if (safe && result == 1) safe->controller_.editRouting(project::RemoveTrack { id }, source);
        });
}

void Timeline::toggleTrackSwitch(const project::Id& id, bool project::Track::* field)
{
    const auto source = controller_.snapshot();
    const auto track = source.project->tracks.find(id);
    if (track == source.project->tracks.end()) return;

    auto updated = track->second;
    updated.*field = !(updated.*field);
    controller_.applyClipCommands(project::Apply { {
        project::Put<project::Track> { track->first, std::move(updated), project::PutMode::replace }
    } }, source);
}

void Timeline::scaleTrackHeights(double factor)
{
    const auto source = controller_.snapshot();
    auto heights = trackHeights_;
    for (const auto& id : source.project->trackOrder) {
        const auto found = heights.find(id);
        const auto height = found == heights.end() ? defaultTrackHeight : found->second;
        heights[id] = juce::jlimit(minimumTrackHeight, maximumTrackHeight, juce::roundToInt(height * factor));
    }
    setTrackHeights(std::move(heights));
    refresh(lastMinimumWidth_, lastMinimumHeight_);
    if (onTrackHeightsChanged) onTrackHeightsChanged();
}

void Timeline::setCycleFromSelection()
{
    const auto source = controller_.snapshot();
    const auto copied = project::copyClips(source, selected_);
    if (const auto* selection = std::get_if<project::ClipClipboard>(&copied))
        controller_.setPlaybackLoop(selection->begin, selection->end, true);
}

void Timeline::invertSelection()
{
    const auto source = controller_.snapshot();
    std::set<project::Id> inverted;
    const auto collect = [&](const auto& clips) {
        for (const auto& [id, clip] : clips)
            if (!selected_.contains(id)) inverted.insert(id);
    };
    collect(source.project->audioClips);
    collect(source.project->midiClips);
    selectClips(std::move(inverted));
}

bool Timeline::keyPressed(const juce::KeyPress& key)
{
    if (onPerformanceKey && onPerformanceKey(key)) return true;

    if (key == juce::KeyPress::escapeKey) {
        if (projectStartDrag_) {
            projectStartDrag_.reset();
            playheadGrabOffset_.reset();
            repaint();
            return true;
        }
        if (!gesture_ && !loopGesture_) songRange_.reset();
        gesture_.reset();
        loopGesture_.reset();
        repaint();
        return true;
    }

    const auto action = shortcuts_.actionFor(key, ShortcutContext::timeline);
    if (!action) return false;

    using Action = ShortcutAction;
    switch (*action) {
        case Action::previousTrack: navigateTrack(-1); break;
        case Action::nextTrack: navigateTrack(1); break;
        case Action::previousItem: navigateClip(-1); break;
        case Action::nextItem: navigateClip(1); break;
        case Action::nudgeLeft: nudgeClips(-1); break;
        case Action::nudgeRight: nudgeClips(1); break;
        case Action::selectAll: selectAll(); break;
        case Action::deselectAll: selectClips({}); break;
        case Action::invertSelection: invertSelection(); break;
        case Action::deleteSelection: deleteSelected(); break;
        case Action::cut: copySelected(true); break;
        case Action::copy: copySelected(false); break;
        case Action::paste: pasteCopied(); break;
        case Action::repeatSelection: duplicateSelected(); break;
        case Action::splitAtPlayhead: splitSelected(); break;
        case Action::cycleFromSelection: setCycleFromSelection(); break;
        case Action::deleteTrack: confirmDeleteTrack(selectedTrack_, controller_.snapshot()); break;
        case Action::muteTrack: toggleTrackSwitch(selectedTrack_, &project::Track::muted); break;
        case Action::soloTrack: toggleTrackSwitch(selectedTrack_, &project::Track::solo); break;
        case Action::armTrack: if (onTrackInput) onTrackInput(selectedTrack_, false); break;
        case Action::bounceTrack: if (onBounceTrack) onBounceTrack(); break;
        case Action::zoomTrackIn:
        case Action::zoomTrackOut: {
            if (const auto row = rowFor(selectedTrack_)) {
                const auto factor = *action == Action::zoomTrackIn ? 1.25 : 0.8;
                resizeTrack(selectedTrack_, juce::roundToInt(rowHeight(*row) * factor));
                if (onTrackHeightsChanged) onTrackHeightsChanged();
            }
            break;
        }
        case Action::resetTrackZoom:
            if (rowFor(selectedTrack_)) {
                resizeTrack(selectedTrack_, defaultTrackHeight);
                if (onTrackHeightsChanged) onTrackHeightsChanged();
            }
            break;
        case Action::zoomVerticalIn: scaleTrackHeights(1.25); break;
        case Action::zoomVerticalOut: scaleTrackHeights(0.8); break;
        default: return false;
    }
    return true;
}

}
