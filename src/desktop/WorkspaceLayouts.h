#pragma once

#include "ShellParts.h"

#include <optional>

namespace ayotbi::desktop {

struct SavedWindowPlacement {
    juce::Rectangle<int> windowBounds, displayBounds;
    double displayScale = 1.0;
    bool primary = false;
    bool operator==(const SavedWindowPlacement&) const = default;
};

struct WorkspaceLayout {
    SidebarView sidebar = SidebarView::browser, lastSidebar = SidebarView::browser;
    int sidebarWidth = minimumSidebarWidth, detailHeight = 260, detailTab = 0;
    bool detailOpen = false;
    double zoom = 90.0;
    juce::Point<int> timelineScroll;
    SavedWindowPlacement window;
    bool operator==(const WorkspaceLayout&) const = default;
};

[[nodiscard]] juce::var encodeWorkspaceLayout(const WorkspaceLayout&);
[[nodiscard]] std::optional<WorkspaceLayout> decodeWorkspaceLayout(const juce::var&);
[[nodiscard]] juce::Rectangle<int> restoreWorkspaceWindow(const SavedWindowPlacement&,
    const juce::Array<juce::Displays::Display>&);

}
