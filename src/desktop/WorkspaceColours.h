#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>

// Semantic colour and type tokens shared by every desktop surface.
// Components name the role of a colour instead of writing literals so that one palette drives the whole app.
namespace ayotbi::desktop::workspaceColours {

// Surfaces, from the window background up to hovered controls.
inline const juce::Colour background { 0xff15171a };
inline const juce::Colour sidebar { 0xff1a1c20 };
inline const juce::Colour surface { 0xff1f2226 };
inline const juce::Colour raised { 0xff2a2e33 };
inline const juce::Colour hoverFill { 0xff343940 };
inline const juce::Colour separator { 0xff30353b };

// Text.
inline const juce::Colour text { 0xffe6e9ec };
inline const juce::Colour secondary { 0xffa3acb5 };
inline const juce::Colour disabled { 0xff6b737b };

// Interaction.
inline const juce::Colour accent { 0xffd8f479 };
inline const juce::Colour accentText { 0xff17220c };
inline const juce::Colour selectionFill { 0xff33402a };
inline const juce::Colour focusRing { accent };

// Musical states.
inline const juce::Colour recordColour { 0xffe5534b };
inline const juce::Colour soloColour { 0xff5fb3f0 };
inline const juce::Colour muteColour { 0xfff0b44c };
inline const juce::Colour punchColour { 0xfff59568 };
inline const juce::Colour markerColour { 0xffd9a1fb };
inline const juce::Colour noteFill { 0xff5dd6c5 };
inline const juce::Colour highlightColour { 0xfff1ca78 };

// Feedback.
inline const juce::Colour infoColour { 0xff6cb6ff };
inline const juce::Colour warningColour { 0xffe2be78 };

// Source control decorations follow the meaning VS Code gives each letter.
inline const juce::Colour gitAdded { 0xff81b88b };
inline const juce::Colour gitModified { 0xffe2c08d };
inline const juce::Colour gitDeleted { 0xffc74e39 };
inline const juce::Colour gitConflict { 0xffe4676b };

// Track colours. Projects store an index into this palette.
inline const std::array<juce::Colour, 16> trackPalette {
    juce::Colour(0xff74d6c1), juce::Colour(0xffb9a1f1), juce::Colour(0xffefb573), juce::Colour(0xff8fb6ee),
    juce::Colour(0xffe98a8a), juce::Colour(0xffa6d672), juce::Colour(0xfff0d36b), juce::Colour(0xff6fc7e8),
    juce::Colour(0xffd59ad8), juce::Colour(0xff9ea7f5), juce::Colour(0xffe8a56b), juce::Colour(0xff7fd9a0),
    juce::Colour(0xffc7b089), juce::Colour(0xff8ccfcf), juce::Colour(0xfff29bb8), juce::Colour(0xffb5bcc4)
};

[[nodiscard]] inline juce::Colour trackColour(std::size_t index) { return trackPalette[index % trackPalette.size()]; }

// Type scale. Only these four sizes are used.
inline constexpr float captionSize = 11.0f;
inline constexpr float bodySize = 12.0f;
inline constexpr float labelSize = 13.0f;
inline constexpr float titleSize = 15.0f;

[[nodiscard]] inline juce::FontOptions captionFont() { return juce::FontOptions(captionSize); }
[[nodiscard]] inline juce::FontOptions bodyFont() { return juce::FontOptions(bodySize); }
[[nodiscard]] inline juce::FontOptions labelFont() { return juce::FontOptions(labelSize); }
[[nodiscard]] inline juce::FontOptions titleFont() { return juce::FontOptions(titleSize, juce::Font::bold); }
[[nodiscard]] inline juce::FontOptions strongFont(float size = bodySize) { return juce::FontOptions(size, juce::Font::bold); }

// Spacing follows a 4 px grid.
inline constexpr int gridUnit = 4;
inline constexpr int controlHeight = 24;
inline constexpr int compactControlHeight = 20;

}
