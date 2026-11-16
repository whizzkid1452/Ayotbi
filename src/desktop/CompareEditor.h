#pragma once

#include "DesktopController.h"
#include "ScmChanges.h"

namespace ayotbi::desktop {

// The diff editor: an editor tab over the arrangement listing changed objects on the left and, for the selected
// object, each property with its value before and after. It follows the controller's current version comparison.
class CompareEditor final : public juce::Component, private juce::Timer {
public:
    explicit CompareEditor(DesktopController&);
    ~CompareEditor() override;
    void focus(const std::optional<project::MusicObject>&);
    [[nodiscard]] juce::String title() const;
    std::function<void()> onDetails;
    std::function<void(const project::MusicObject&)> onReveal;
    void paint(juce::Graphics&) override;
    void resized() override;

private:
    class Objects;
    class Properties;
    void timerCallback() override;
    void refresh();
    void select(int row);

    DesktopController& controller_;
    std::vector<ChangeRow> rows_;
    std::unique_ptr<Objects> objects_;
    std::unique_ptr<Properties> properties_;
    juce::ListBox objectList_, propertyList_;
    juce::Label heading_, status_;
    juce::TextButton details_ { juce::String::fromUTF8("비교·병합 패널") }, reveal_ { juce::String::fromUTF8("편곡에서 보기") };
    int selected_ = -1;
    std::optional<project::MusicObject> wanted_;
    std::uint64_t shown_ = std::numeric_limits<std::uint64_t>::max();
};

}
