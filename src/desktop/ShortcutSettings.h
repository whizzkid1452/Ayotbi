#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <optional>

namespace ayotbi::desktop {

enum class ShortcutAction {
    playPause, record, goToBeginning, stop, rewind,
    forward, fastRewind, fastForward, goToPosition, cycle,
    cycleFromSelection, goToLeftLocator, goToRightLocator, metronome, autopunch,
    addMarker, addMarkerExact, previousMarker, nextMarker,
    newProject, newEmptyProject, openProject, save, saveAs, importAudio,
    bounce, undo, redo, selectAll, deselectAll,
    invertSelection, deleteSelection, cut, copy, paste,
    repeatSelection, splitAtPlayhead, previousItem, nextItem, nudgeLeft,
    nudgeRight, transposeUp, transposeDown, octaveUp, octaveDown,
    quantize, previousTrack, nextTrack, newAudioTrack, newInstrumentTrack,
    deleteTrack, muteTrack, soloTrack, armTrack, bounceTrack,
    zoomTrackIn, zoomTrackOut, resetTrackZoom, browser, browserSearch,
    mixer, pianoRoll, showAutomation, assistant, keyboard,
    shortcutSettings, zoomIn, zoomOut, zoomVerticalIn, zoomVerticalOut,
    resetZoom, commandPalette, sourceControl, sidebar, detail,
    switchDetail, count
};

enum class ShortcutContext : unsigned { workspace = 1, timeline = 2, pianoRoll = 4, automation = 8 };

class ShortcutSettings {
public:
    ShortcutSettings();
    static const ShortcutSettings& defaults();
    void load(const juce::PropertiesFile& settings);
    void save(juce::PropertiesFile& settings) const;
    void reset();
    [[nodiscard]] juce::String assign(ShortcutAction, const juce::KeyPress&);
    [[nodiscard]] std::optional<ShortcutAction> actionFor(const juce::KeyPress&, ShortcutContext = ShortcutContext::workspace) const;
    [[nodiscard]] juce::KeyPress keyFor(ShortcutAction action) const;

private:
    void applyOverrides();

    static constexpr auto actionCount = static_cast<std::size_t>(ShortcutAction::count);
    std::array<std::optional<juce::KeyPress>, actionCount> overrides_ {};
    std::array<juce::KeyPress, actionCount> keys_;
};

std::unique_ptr<juce::Component> createShortcutSettingsPanel(ShortcutSettings&, std::function<void()> onChange);

}
