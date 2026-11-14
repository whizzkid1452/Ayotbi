#pragma once

#include "project/Project.h"

#include <juce_gui_basics/juce_gui_basics.h>

namespace ayotbi::desktop {

class InputPanel : public juce::Component {
public:
    virtual bool selectInputTrack(const project::Id&) = 0;
    [[nodiscard]] virtual bool canStartInput() const = 0;
    virtual void beginInput(bool record) = 0;
};

}
