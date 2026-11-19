#pragma once

#include "DesktopController.h"

namespace ayotbi::desktop {

class GridSelector final : public juce::ComboBox {
public:
    explicit GridSelector(DesktopController& controller) : controller_(controller)
    {
        setTitle(juce::String::fromUTF8("스냅 격자"));
        for (const auto& [division, name] : choices_)
            addItem(juce::String::fromUTF8(name), static_cast<int>(division));

        onChange = [this] { controller_.setGridDivision(static_cast<project::GridDivision>(getSelectedId())); };
        refresh();
    }

    void refresh()
    {
        const auto source = controller_.snapshot();
        for (const auto& [division, name] : choices_) {
            (void)name;
            setItemEnabled(static_cast<int>(division), project::gridStep(*source.project, division).has_value());
        }
        setSelectedId(static_cast<int>(controller_.gridDivision()), juce::dontSendNotification);
    }

private:
    DesktopController& controller_;
    static constexpr std::pair<project::GridDivision, const char*> choices_[] {
        { project::GridDivision::off, "스냅 끄기" },
        { project::GridDivision::adaptive, "스냅 자동" },
        { project::GridDivision::bar, "스냅 마디" },
        { project::GridDivision::quarter, "스냅 1/4" },
        { project::GridDivision::eighth, "스냅 1/8" },
        { project::GridDivision::sixteenth, "스냅 1/16" },
        { project::GridDivision::thirtySecond, "스냅 1/32" },
        { project::GridDivision::quarterTriplet, "스냅 1/4T" },
        { project::GridDivision::eighthTriplet, "스냅 1/8T" },
        { project::GridDivision::sixteenthTriplet, "스냅 1/16T" },
        { project::GridDivision::thirtySecondTriplet, "스냅 1/32T" },
    };
};

}
