#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace ayotbi::desktop {

inline void updateAccessibleTitle(juce::Component& component, const juce::String& title)
{
    if (component.getTitle() == title) return;

    component.setTitle(title);
    if (component.isShowing())
        if (auto* handler = component.getAccessibilityHandler())
            handler->notifyAccessibilityEvent(juce::AccessibilityEvent::titleChanged);
}

}
