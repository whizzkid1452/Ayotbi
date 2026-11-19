#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <optional>

namespace ayotbi::desktop {

enum class ShortcutAction {
    playPause, save, undo, redo, commandPalette, browser, sourceControl, sidebar,
    detail, switchDetail, zoomIn, zoomOut, resetZoom
};

class ShortcutSettings {
public:
    ShortcutSettings();
    void load(const juce::PropertiesFile& settings);
    void save(juce::PropertiesFile& settings) const;
    void reset();
    [[nodiscard]] juce::String assign(ShortcutAction, const juce::KeyPress&);
    [[nodiscard]] std::optional<ShortcutAction> actionFor(const juce::KeyPress&) const;
    [[nodiscard]] juce::KeyPress keyFor(ShortcutAction action) const;

private:
    std::array<juce::KeyPress, static_cast<std::size_t>(ShortcutAction::resetZoom) + 1> keys_;
};

std::unique_ptr<juce::Component> createShortcutSettingsPanel(ShortcutSettings&, std::function<void()> onChange);

}
