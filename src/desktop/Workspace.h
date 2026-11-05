#pragma once

#include "Timeline.h"

namespace ayotbi::desktop {

class Workspace final : public juce::Component, public juce::FileDragAndDropTarget, private juce::Timer {
public:
    explicit Workspace(juce::File folder, bool demo = false);
    ~Workspace() override;
    void paint(juce::Graphics&) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress&) override;
    bool isInterestedInFileDrag(const juce::StringArray&) override { return true; }
    void filesDropped(const juce::StringArray&, int, int) override;
    [[nodiscard]] bool canClose() const { return !controller_.busy() && (!controller_.dirty() || controller_.snapshot().revision == 0); }
    void save() { controller_.save(); }

private:
    void timerCallback() override;
    void refresh();
    void chooseAudio();
    void chooseProject();
    DesktopController controller_;
    Timeline timeline_;
    juce::Viewport viewport_;
    juce::TextButton import_ { juce::String::fromUTF8("오디오 가져오기") }, open_ { juce::String::fromUTF8("열기") }, save_ { juce::String::fromUTF8("저장") },
        play_ { juce::String::fromUTF8("재생") }, stop_ { juce::String::fromUTF8("처음으로") }, undo_ { juce::String::fromUTF8("실행 취소") }, redo_ { juce::String::fromUTF8("다시 실행") }, demo_ { juce::String::fromUTF8("데모 열기") };
    juce::Slider zoom_;
    juce::Label status_, position_;
    std::unique_ptr<juce::FileChooser> chooser_;
};

}
