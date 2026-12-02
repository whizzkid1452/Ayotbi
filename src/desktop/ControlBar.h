#pragma once

#include "DragNumberField.h"
#include "GridSelector.h"
#include "TransportButton.h"
#include "ShortcutSettings.h"

namespace ayotbi::desktop {

// The transport row. Every global playback setting is visible and editable here without opening a dialog.
class ControlBar final : public juce::Component {
public:
    explicit ControlBar(DesktopController&);
    std::function<void()> onRecord;
    std::function<void(bool)> onComputerKeysChanged;
    [[nodiscard]] bool computerKeysEnabled() const { return computerKeys_.getToggleState(); }
    std::function<void(const juce::String&)> onStatus;

    // Reads project and transport state. Called after every controller change.
    void refresh();
    // Updates the playhead readouts. Called from the workspace timer.
    void tick();
    bool performShortcut(ShortcutAction);
    void showShortcutHints(const ShortcutSettings&);
    void beginTempoEdit() { tempo_.beginTextEdit(); }
    [[nodiscard]] GridSelector& grid() { return grid_; }
    void paint(juce::Graphics&) override;
    void resized() override;

private:
    [[nodiscard]] bool available() const;
    void showMeterMenu();
    void showTimeMap(const project::Project&);
    [[nodiscard]] project::Ticks playheadTicks(const project::Project&) const;
    [[nodiscard]] const project::TempoPoint& activeTempo(const project::Project&) const;
    [[nodiscard]] const project::TimeSignature& activeMeter(const project::Project&) const;
    void showMetronomeMenu();
    void commitLoop(bool begin, double ticks);

    DesktopController& controller_;
    DragNumberField tempo_ { juce::String::fromUTF8("템포 BPM") };
    juce::TextButton meter_;
    TransportButton click_ { TransportButton::Icon::metronome };
    TransportButton rewind_ { TransportButton::Icon::rewind }, play_ { TransportButton::Icon::play }, stop_ { TransportButton::Icon::stop },
        record_ { TransportButton::Icon::record };
    DragNumberField position_ { juce::String::fromUTF8("재생 위치 마디.박.16분") };
    juce::Label time_;
    juce::TextButton loop_ { juce::String::fromUTF8("루프") }, punch_ { juce::String::fromUTF8("펀치") };
    DragNumberField loopBegin_ { juce::String::fromUTF8("루프 시작") }, loopEnd_ { juce::String::fromUTF8("루프 끝") };
    GridSelector grid_;
    juce::ToggleButton computerKeys_ { juce::String::fromUTF8("키보드 연주") };
    MetronomeMode enabledClickMode_ = MetronomeMode::playbackAndRecording;
    std::vector<int> dividers_;
};

}
