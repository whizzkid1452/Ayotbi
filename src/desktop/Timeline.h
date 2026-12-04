#pragma once

#include "project/SongForm.h"
#include "project/TrackFolderEdit.h"

#include "DesktopController.h"
#include "AutomationCurveView.h"
#include <juce_audio_utils/juce_audio_utils.h>

#include <variant>

namespace ayotbi::desktop {

class Timeline final : public juce::Component, public juce::DragAndDropTarget, private juce::ChangeListener {
    static constexpr int barLabelHeight = 20;
    static constexpr int markerLabelHeight = 13;
    static constexpr int rulerTicksHeight = 20;
    static constexpr int rangeLineHeight = 2;

public:
    void editClipSourceOffset();
    static constexpr int headerWidth = 196;

    explicit Timeline(DesktopController&, const ShortcutSettings& = ShortcutSettings::defaults());
    [[nodiscard]] const ShortcutSettings& shortcuts() const { return shortcuts_; }
    ~Timeline() override;
    void refresh(int minimumWidth, int minimumHeight);
    [[nodiscard]] int rulerHeight() const { return rulerTicksTop_ + rulerTicksHeight; }
    void setZoom(double pixelsPerSecond);
    void paint(juce::Graphics&) override;
    void mouseDoubleClick(const juce::MouseEvent&) override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    bool keyPressed(const juce::KeyPress&) override;
    void splitSelected();
    void showTempoEditor(project::Ticks position);
    void deleteSelected();
    void selectClip(project::Id);
    void selectTrack(project::Id);
    void showAutomationLane(project::Id lane);
    void setInputTracks(std::set<project::Id> armed, std::set<project::Id> monitored);
    [[nodiscard]] std::optional<DesktopController::ImportPlacement> importPlacement(juce::Point<int>) const;
    [[nodiscard]] const project::Id& selectedClip() const { return primary_; }
    [[nodiscard]] const project::Id& selectedTrack() const { return selectedTrack_; }
    [[nodiscard]] const std::set<project::Id>& selectedClips() const { return selected_; }
    std::function<void()> onSelection;
    std::function<void(project::Id)> onMidiEdit, onMidiTrackEdit;
    std::function<bool(const juce::KeyPress&)> onPerformanceKey;
    std::function<void(const project::Id&, bool monitor)> onTrackInput;
    std::function<void()> onBounceTrack;
    std::function<void(const juce::String&)> onDropStatus;
    [[nodiscard]] double zoom() const { return controller_.timelineZoom(); }
    [[nodiscard]] int trackTop(std::size_t index) const { return rowTop(index); }
    [[nodiscard]] int trackHeightAt(std::size_t index) const { return rowHeight(index); }
    [[nodiscard]] const std::map<project::Id, int>& trackHeights() const { return trackHeights_; }
    void setTrackHeights(std::map<project::Id, int>);
    void resizeTrack(const project::Id&, int height);
    void zoomBy(double factor);
    std::function<void()> onTrackHeightsChanged, onZoomChanged;
    void mouseMagnify(const juce::MouseEvent&, float scaleFactor) override;
    bool isInterestedInDragSource(const SourceDetails&) override;
    void itemDragEnter(const SourceDetails&) override;
    void itemDragMove(const SourceDetails&) override;
    void itemDragExit(const SourceDetails&) override;
    void itemDropped(const SourceDetails&) override;
    // Quick diff: marks objects that differ from HEAD. Letters are 'A' added, 'M' modified; deleted clips are drawn
    // as markers at their recorded position on their track.
    struct ChangeMarks {
        std::map<project::Id, char> tracks, clips;
        std::vector<std::pair<project::Id, project::Ticks>> deleted;
        bool operator==(const ChangeMarks&) const = default;
    };
    void setChangeMarks(ChangeMarks);
    // Called with the file a browser drag placed into the project.
    std::function<void(const juce::File&)> onSoundDropped;
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

    static constexpr int defaultTrackHeight = 84;
    static constexpr int minimumTrackHeight = 44;
    static constexpr int maximumTrackHeight = 240;

private:
    void changeListenerCallback(juce::ChangeBroadcaster*) override { repaint(); }
    void selectClips(std::set<project::Id>, project::Id primary = {});
    void selectAll();
    void navigateTrack(int direction);
    void navigateClip(int direction);
    void nudgeClips(int direction);
    void updateAccessibleSelection(bool announce = false);
    void copySelected(bool cut);
    void pasteCopied();
    void duplicateSelected(project::MidiPasteMode = project::MidiPasteMode::copyPattern);
    void paste(const project::ClipClipboard&, project::Ticks, const project::ProjectSnapshot&,
        project::MidiPasteMode = project::MidiPasteMode::copyPattern);
    void editClipRepetitions();
    void moveSelectionToNewTracks();
    void showEditMenu(juce::Point<int> screenPosition);
    void showTimeMenu(const juce::MouseEvent&, const project::ProjectSnapshot&);
    [[nodiscard]] juce::PopupMenu songFormMenu(project::Ticks atBar, const project::ProjectSnapshot&);
    void nameSongSection(project::Ticks, const project::ProjectSnapshot&);
    void editSongForm(project::SongFormEdit, const project::ProjectSnapshot&);
    void paintSongRange(juce::Graphics&, const project::Project&) const;
    void showTempoEditor(project::Ticks, const project::ProjectSnapshot&);
    void paintTimeGrid(juce::Graphics&, const project::Project&) const;
    [[nodiscard]] juce::Rectangle<int> projectStartHandleBounds() const;
    [[nodiscard]] bool canExtendProjectStart() const;
    void beginProjectStartDrag(float x);
    void previewProjectStartDrag(float x);
    void paintProjectStartHandle(juce::Graphics&, const project::Project&) const;
    [[nodiscard]] int playheadPixel(double seconds) const;
    [[nodiscard]] juce::Rectangle<float> playheadHandleBounds(int pixel) const;
    void paintPlayhead(juce::Graphics&) const;
    int rulerTicksTop_ = barLabelHeight;
    class TrackHeader;
    void refreshTrackHeaders(const project::ProjectSnapshot&);
    void confirmDeleteTrack(const project::Id&, const project::ProjectSnapshot&);
    void toggleTrackSwitch(const project::Id&, bool project::Track::* field);
    void scaleTrackHeights(double factor);
    void setCycleFromSelection();
    void invertSelection();
    void showTrackMenu(const project::Id&, juce::Rectangle<int> anchor);
    void showFolderMenu(const project::Id&, juce::Rectangle<int> anchor);
    void showFolderNameEditor(std::optional<project::Id> folder, std::optional<project::Id> track);
    void toggleFolder(const project::Id&);
    void showRenameTrack(const project::Id&, const project::ProjectSnapshot&);
    std::map<project::Id, std::unique_ptr<TrackHeader>> trackHeaders_;
    class FolderHeader;
    std::map<project::Id, std::unique_ptr<FolderHeader>> folderHeaders_;
    std::vector<project::TrackRow> rows_;
    [[nodiscard]] std::optional<std::size_t> rowFor(const project::Id&) const;
    juce::AudioThumbnail& thumbnail(const std::string& hash);
    [[nodiscard]] juce::Rectangle<int> clipBounds(const project::Id& trackId,
        double startSeconds, double lengthSeconds) const;
    [[nodiscard]] juce::Rectangle<int> clipBounds(const project::Project&, const project::AudioClip&) const;
    [[nodiscard]] juce::Rectangle<int> clipBounds(const project::Project&, const project::MidiClip&) const;
    template <typename Clips>
    [[nodiscard]] const typename Clips::value_type* clipAt(const project::Project&, const Clips&, juce::Point<int>) const;
    template <typename Clip>
    [[nodiscard]] const Clip& clipForPaint(const project::Id&, const Clip&) const;

    using TimelineClip = std::variant<project::AudioClip, project::MidiClip>;
    enum class DragMode { move, trimLeft, trimRight, fadeIn, fadeOut };
    struct ClipDrop {
        std::vector<project::ClipMove> moves;
        std::optional<project::ClipTrackInsertion> insertion;
        std::vector<project::Id> newTracks;
        project::Ticks start;
        std::size_t targetRow = 0;
        bool copy = false;
        juce::String error;
    };
    struct Gesture {
        project::ProjectSnapshot source;
        project::Id clipId;
        TimelineClip original;
        DragMode mode;
        juce::Point<float> origin;
        project::GridDivision gridDivision;
        std::set<project::Id> moving;
        std::map<project::Id, TimelineClip> moved;
        bool keepTrack = false;
        project::Apply edgeChange;
        std::optional<ClipDrop> drop {};
        juce::Point<int> originalSize {};
    };
    struct LoopGesture {
        project::ProjectSnapshot source;
        project::Ticks origin, current;
        project::GridDivision gridDivision;
        bool songForm = false;
        bool seekOnClick = false;
    };
    [[nodiscard]] std::optional<project::Ticks> tickAtRuler(
        const project::Project&, float x, project::GridDivision) const;
    [[nodiscard]] std::optional<project::Ticks> tempoPointAtRuler(
        const project::Project&, project::Ticks cursor, float x) const;
    void paintPlaybackLoop(juce::Graphics&, const project::Project&) const;
    [[nodiscard]] ClipDrop previewMove(const Gesture&, juce::Point<float>, bool copy) const;
    static void paintClipSurface(juce::Graphics&, juce::Rectangle<int>, juce::Colour, bool selected);
    void paintClipDrop(juce::Graphics&, const project::Project&, juce::Rectangle<int> visible);
    bool commitDrop(const ClipDrop&, const project::ProjectSnapshot&, const project::Id& primary);
    [[nodiscard]] bool canDropClips() const;
    [[nodiscard]] juce::Point<float> scrollClipDrag(const juce::MouseEvent&);
    void cancelClipGesture();
    void focusLost(FocusChangeType) override;
    void visibilityChanged() override;
    int rowTop(std::size_t index) const;
    int rowHeight(std::size_t index) const;
    std::map<project::Id, int> trackHeights_;
    std::optional<juce::Point<int>> dropPoint_;
    ChangeMarks changeMarks_;
    std::vector<int> rowHeights_;
    int lastMinimumWidth_ = 0, lastMinimumHeight_ = 0;
    [[nodiscard]] std::optional<std::size_t> trackRowAt(int y) const;
    DesktopController& controller_;
    const ShortcutSettings& shortcuts_;
    AutomationCurveView automationCurve_ { controller_, shortcuts_ };
    project::Id automationLane_;
    std::optional<std::size_t> automationTrack_;
    juce::AudioFormatManager formats_;
    juce::AudioThumbnailCache cache_ { 32 };
    std::map<std::string, std::unique_ptr<juce::AudioThumbnail>> thumbnails_;
    project::Id generation_;
    std::shared_ptr<const project::Project> compSource_;
    project::CompClips comp_;
    project::Id primary_, selectedTrack_;
    std::set<project::Id> armedTracks_, monitoredTracks_;
    std::set<project::Id> selected_;
    std::optional<project::ClipClipboard> clipboard_;
    juce::File clipboardFolder_;
    std::optional<Gesture> gesture_;
    std::optional<LoopGesture> loopGesture_;
    struct ProjectStartDrag {
        project::ProjectSnapshot source;
        float originX;
        double pixelsPerBar;
        int maximumBars;
        int addedBars = 0;
    };
    std::optional<ProjectStartDrag> projectStartDrag_;
    std::optional<double> playheadGrabOffset_;
    std::optional<project::TakeRange> songRange_;
    static constexpr int automationHeight = 124;
};

}
