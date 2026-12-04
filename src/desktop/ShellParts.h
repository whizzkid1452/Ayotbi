#pragma once

#include "Icons.h"

namespace ayotbi::desktop {

enum class SidebarView { none, browser, sourceControl, reviews };

inline constexpr int minimumSidebarWidth = 216;

// VS Code style activity bar: one icon per sidebar view, with an indicator for the open view and a change badge.
class ActivityBar final : public juce::Component {
public:
    static constexpr int width = 48;

    ActivityBar();
    ~ActivityBar() override;
    void setActive(SidebarView);
    void setBadge(SidebarView, int count, bool dot = false);
    std::function<void(SidebarView)> onSelect;
    void paint(juce::Graphics&) override;
    void resized() override;

private:
    class Item;
    std::vector<std::unique_ptr<Item>> items_;
};

// A thin draggable edge between two areas.
class ResizeHandle final : public juce::Component {
public:
    explicit ResizeHandle(bool horizontal);
    void setCollapsed(bool collapsed) { if (collapsed_ != collapsed) { collapsed_ = collapsed; repaint(); } }
    std::function<void()> onDragStart;
    std::function<void(int delta)> onDrag;
    std::function<void()> onDragEnd;
    void paint(juce::Graphics&) override;
    void mouseEnter(const juce::MouseEvent&) override { repaint(); }
    void mouseExit(const juce::MouseEvent&) override { repaint(); }
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;

private:
    bool horizontal_, collapsed_ = false;
};

// Bottom status bar. The left side carries source control items, the centre shows the status or the help text of
// the control under the mouse (like an info view), and the right side shows audio device information.
class StatusBar final : public juce::Component {
public:
    static constexpr int height = 30;

    StatusBar();
    ~StatusBar() override;
    void setBranch(const juce::String& label, const juce::String& tooltip);
    void setSync(const juce::String& label, const juce::String& tooltip, bool busy, bool publish = false);
    void setStatus(const juce::String&);
    void setRight(const juce::String&);
    [[nodiscard]] const juce::String& help() const { return help_; }
    std::function<void()> onBranch, onSync;
    void paint(juce::Graphics&) override;
    void resized() override;

private:
    class Item;
    void mouseMove(const juce::MouseEvent&) override;
    void mouseExit(const juce::MouseEvent&) override;
    void updateHelp(juce::Component*);
    std::unique_ptr<Item> branch_, sync_;
    juce::String status_, help_, right_;
};

// The reviews sidebar view opens product and GitHub pull requests in the detail area.
class ReviewsView final : public juce::Component {
public:
    ReviewsView();
    std::function<void()> onProductReviews, onGitHubReviews;
    void paint(juce::Graphics&) override;
    void resized() override;

private:
    juce::Label title_, notice_;
    juce::TextButton product_ { juce::String::fromUTF8("제품 PR 목록") }, github_ { juce::String::fromUTF8("GitHub PR") };
};

}
