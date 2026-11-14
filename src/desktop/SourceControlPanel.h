#pragma once

#include "DesktopController.h"

namespace ayotbi::desktop {

class SourceControlPanel final : public juce::Component, private juce::ListBoxModel, private juce::Timer {
public:
    explicit SourceControlPanel(DesktopController&);
    ~SourceControlPanel() override;

    void paint(juce::Graphics&) override;
    void resized() override;
    void toggle();
    void setExpanded(bool);
    [[nodiscard]] int desiredWidth() const { return expanded_ ? 346 : 44; }
    std::function<void()> onToggle;
    std::function<void(std::unique_ptr<juce::Component>)> onOpenPanel;

private:
    struct GraphLink { int begin, end, colour; };
    struct GraphRow {
        int lane = 0, colour = 0, width = 1;
        std::vector<GraphLink> incoming, outgoing;
    };

    void timerCallback() override;
    void refreshGraph();
    void searchGraph(bool next);
    int getNumRows() override;
    void paintListBoxItem(int, juce::Graphics&, int, int, bool) override;
    juce::String getNameForRow(int) override;
    void listBoxItemDoubleClicked(int, const juce::MouseEvent&) override;
    void returnKeyPressed(int index) override { compare(index); }
    void compare(int);
    DesktopController& controller_;
    juce::File loadedFolder_;
    bool expanded_ = false, showChanges_ = true, showGraph_ = true;
    juce::TextButton rail_, refresh_, branch_, commit_, sync_, review_, changes_, graphHeader_;
    juce::Label title_, changeRow_, status_;
    juce::TextButton github_ { "GitHub PR" };
    juce::TextButton compareChanges_ { juce::String::fromUTF8("음악 변경 비교") };
    juce::TextButton moreCommits_ { juce::String::fromUTF8("이전 커밋 더 보기") };
    juce::ComboBox graphReference_;
    juce::TextEditor graphSearch_;
    juce::ListBox graph_;
    std::vector<version::GraphEntry> commits_;
    std::vector<version::GraphReference> references_;
    std::vector<GraphRow> rows_;

};

}
