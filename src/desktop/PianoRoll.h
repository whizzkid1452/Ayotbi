#pragma once
#include "DesktopController.h"
#include "ShortcutSettings.h"
#include "MidiStepCapture.h"

#include <array>

namespace ayotbi::desktop {
class PianoRoll final : public juce::Component {
public:
    explicit PianoRoll(DesktopController&, const ShortcutSettings& = ShortcutSettings::defaults());
    void setClip(project::Id);
    void setComparisonClips(std::set<project::Id>);
    void setFolded(bool);
    void setStepInput(bool enabled) { stepInput_ = enabled; }
    void insertStepChord(std::span<const MidiStepNote>);
    [[nodiscard]] int pitchAtY(int y) const;
    [[nodiscard]] int yForPitch(int pitch) const;
    void refresh();
    [[nodiscard]] const project::Id& clipId() const { return clipId_; }
    [[nodiscard]] const std::set<project::Id>& selectedNotes() const { return selected_; }
    void selectNotes(std::set<project::Id>);
    [[nodiscard]] juce::Rectangle<float> noteBounds(const project::Id&) const;
    [[nodiscard]] project::Ticks snapStep(const project::Project&) const;
    void showQuantizeOptions();
    void deleteSelected();
    void selectAll();
    void paint(juce::Graphics&) override;
    void paintRuler(juce::Graphics&, juce::Rectangle<int>, int horizontalOffset) const;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDoubleClick(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    bool keyPressed(const juce::KeyPress&) override;
    std::function<void()> onSelection;
    static constexpr int keyWidth = 64, rulerHeight = 0, rowHeight = 16;
private:
    struct Gesture {
        project::ProjectSnapshot source;
        std::map<project::Id, project::Note> original, preview;
        juce::Point<float> origin;
        bool resize = false;
        project::Ticks snapStep;
    };
    struct QuantizePreview {
        project::ProjectSnapshot source;
        std::map<project::Id, project::Note> notes;
    };

    [[nodiscard]] const project::Pattern* pattern(const project::ProjectSnapshot&) const;
    [[nodiscard]] juce::Rectangle<float> bounds(const project::Note&, int ticksPerQuarter) const;
    [[nodiscard]] juce::Rectangle<float> noteRectangle(long double ticks, project::Ticks length,
        int pitch, int ticksPerQuarter) const;
    void refreshPitches(const project::Project&, const project::Pattern*);
    void navigateNote(int direction);
    void nudgeNotes(int timeDirection, int pitchDirection);
    void updateAccessibleSelection(bool announce = false);
    void paintComparison(juce::Graphics&, const project::Project&, juce::Rectangle<int> visible) const;
    DesktopController& controller_;
    const ShortcutSettings& shortcuts_;
    project::Id clipId_;
    std::set<project::Id> selected_, comparisonClips_;
    std::optional<Gesture> gesture_;
    std::optional<QuantizePreview> quantizePreview_;
    std::array<int, 128> pitchRows_ {};
    std::array<int, 128> rowForPitch_ {};
    int rowCount_ = 128;
    bool folded_ = false, stepInput_ = false;
    double pixelsPerQuarter_ = 48;
    long double viewStart_ = 0, activePatternOffset_ = 0;
};
}
