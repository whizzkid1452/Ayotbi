#include "GitOutputPanel.h"
#include "WorkspaceColours.h"

namespace ayotbi::desktop {
namespace {

class GitOutputPanel final : public juce::Component, private juce::Timer {
public:
    explicit GitOutputPanel(DesktopController& controller) : controller_(controller)
    {
        setSize(800, 240);
        getProperties().set("detailFlexible", true);
        getProperties().set("detailMinimumHeight", 120);
        log_.setMultiLine(true);
        log_.setReadOnly(true);
        log_.setScrollbarsShown(true);
        log_.setCaretVisible(false);
        log_.setFont(juce::Font(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), workspaceColours::bodySize, juce::Font::plain)));
        log_.setColour(juce::TextEditor::backgroundColourId, workspaceColours::background);
        log_.setTitle(juce::String::fromUTF8("Git 출력"));
        clear_.setTooltip(juce::String::fromUTF8("화면의 출력만 지웁니다."));
        clear_.onClick = [this] { cleared_ = controller_.gitLog().size(); shown_ = 0; timerCallback(); };
        addAndMakeVisible(log_);
        addAndMakeVisible(clear_);
        startTimerHz(4);
        timerCallback();
    }

    void paint(juce::Graphics& g) override { g.fillAll(workspaceColours::surface); }

    void resized() override
    {
        auto area = getLocalBounds().reduced(12, 6);
        clear_.setBounds(area.removeFromTop(workspaceColours::controlHeight).removeFromRight(110));
        area.removeFromTop(6);
        log_.setBounds(area);
    }

private:
    void timerCallback() override
    {
        if (shown_ == controller_.gitLogRevision()) return;
        shown_ = controller_.gitLogRevision();
        const auto& lines = controller_.gitLog();
        juce::StringArray visible;
        for (std::size_t index = std::min(cleared_, lines.size()); index < lines.size(); ++index) visible.add(lines[index]);
        if (visible.isEmpty()) visible.add(juce::String::fromUTF8("아직 Git 작업 기록이 없습니다."));
        log_.setText(visible.joinIntoString("\n"), false);
        log_.moveCaretToEnd();
    }

    DesktopController& controller_;
    juce::TextEditor log_;
    juce::TextButton clear_ { juce::String::fromUTF8("출력 지우기") };
    std::uint64_t shown_ = std::numeric_limits<std::uint64_t>::max();
    std::size_t cleared_ = 0;
};

}

std::unique_ptr<juce::Component> createGitOutputPanel(DesktopController& controller)
{
    return std::make_unique<GitOutputPanel>(controller);
}

}
