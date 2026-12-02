#pragma once

#include "DragNumberField.h"
#include "Timeline.h"

namespace ayotbi::desktop {

// The clip tab of the detail view. It follows the arrangement selection: audio clips show gain and fades as drag
// fields that apply on release, MIDI clips open the piano roll, and a multiple selection offers the shared actions.
class ClipDetail final : public juce::Component {
public:
    ClipDetail(DesktopController&, Timeline&);
    void refresh();
    void focusEditor();
    [[nodiscard]] bool isMidiEditor() const { return mode_ == Mode::midi; }
    void paint(juce::Graphics&) override;
    void resized() override;

private:
    enum class Mode { none, audio, midi, multiple };
    void showMidi(const project::Id&, const std::set<project::Id>&);
    void applyGain(double);
    void applyEdge(project::ClipEdge, double target);
    void editSampleAdjustment();
    void editWarpMarker();
    void normalizePeak();

    DesktopController& controller_;
    Timeline& timeline_;
    Mode mode_ = Mode::none;
    project::Id shownMidi_;
    std::set<project::Id> shownMidiGroup_;
    std::unique_ptr<juce::Component> pianoRoll_;
    juce::Label heading_, info_, gainLabel_, startLabel_, endLabel_, fadeInLabel_, fadeOutLabel_, hint_;
    DragNumberField start_ { juce::String::fromUTF8("트림 시작 초") }, end_ { juce::String::fromUTF8("트림 끝 초") };
    DragNumberField gain_ { juce::String::fromUTF8("클립 게인 dB") };
    DragNumberField fadeIn_ { juce::String::fromUTF8("페이드 인 ms") }, fadeOut_ { juce::String::fromUTF8("페이드 아웃 ms") };
    juce::TextButton split_ { juce::String::fromUTF8("재생 위치에서 분할") }, erase_ { juce::String::fromUTF8("삭제") },
        crossfade_ { juce::String::fromUTF8("크로스페이드") }, sampleTiming_ { juce::String::fromUTF8("템포 추종·전조…") },
        warp_ { juce::String::fromUTF8("Warp 마커…") }, normalize_ { juce::String::fromUTF8("피크 정규화…") },
        slip_ { juce::String::fromUTF8("내용 이동…") };
    juce::ComboBox chooser_;
    std::vector<project::Id> choices_;
    juce::Colour colour_;
};

}
