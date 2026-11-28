#include "ShellParts.h"

namespace ayotbi::desktop {
namespace {

using namespace workspaceColours;

juce::String tr(const char* text) { return juce::String::fromUTF8(text); }

}

class ActivityBar::Item final : public juce::Button {
public:
    Item(SidebarView view, Icon icon, const juce::String& name) : Button(name), view_(view), icon_(icon)
    {
        setTitle(name);
        setTooltip(name);
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void paintButton(juce::Graphics& g, bool highlighted, bool) override
    {
        const auto area = getLocalBounds().toFloat();
        const bool active = getToggleState();
        if (active) {
            g.setColour(accent);
            g.fillRect(area.withWidth(2.0f).reduced(0.0f, 6.0f));
        }
        if (hasKeyboardFocus(false)) {
            g.setColour(focusRing);
            g.drawRoundedRectangle(area.reduced(4.0f), 4.0f, 1.0f);
        }
        drawIcon(g, icon_, area.withSizeKeepingCentre(22.0f, 22.0f), active || highlighted ? workspaceColours::text : secondary, 1.25f);

        if (count_ <= 0 && !dot_) return;
        const auto label = count_ > 99 ? juce::String("99+") : count_ > 0 ? juce::String(count_) : juce::String();
        const auto badgeWidth = label.isEmpty() ? 8.0f : juce::jmax(16.0f, 7.0f * static_cast<float>(label.length()) + 6.0f);
        const auto badgeHeight = label.isEmpty() ? 8.0f : 16.0f;
        const juce::Rectangle<float> badge { area.getRight() - badgeWidth - 5.0f, area.getBottom() - badgeHeight - 7.0f, badgeWidth, badgeHeight };
        g.setColour(accent);
        g.fillRoundedRectangle(badge, badgeHeight / 2.0f);
        if (label.isEmpty()) return;
        g.setColour(accentText);
        g.setFont(strongFont(captionSize - 1.0f));
        g.drawText(label, badge, juce::Justification::centred);
    }

    void setBadge(int count, bool dot)
    {
        if (count_ == count && dot_ == dot) return;
        count_ = count;
        dot_ = dot;
        repaint();
    }

    [[nodiscard]] SidebarView view() const { return view_; }

private:
    SidebarView view_;
    Icon icon_;
    int count_ = 0;
    bool dot_ = false;
};

ActivityBar::~ActivityBar() = default;

ActivityBar::ActivityBar()
{
    setTitle(tr("액티비티 바"));
    for (const auto& [view, icon, name] : { std::tuple { SidebarView::browser, Icon::browser, tr("소리 탐색 (⌥⌘B)") },
             std::tuple { SidebarView::sourceControl, Icon::sourceControl, tr("소스 제어 (⌃⇧G)") },
             std::tuple { SidebarView::reviews, Icon::reviews, tr("리뷰") } }) {
        auto item = std::make_unique<Item>(view, icon, name);
        item->onClick = [this, view = view] { if (onSelect) onSelect(view); };
        addAndMakeVisible(*item);
        items_.push_back(std::move(item));
    }
}

void ActivityBar::setActive(SidebarView view)
{
    for (auto& item : items_) item->setToggleState(item->view() == view, juce::dontSendNotification);
}

void ActivityBar::setBadge(SidebarView view, int count, bool dot)
{
    for (auto& item : items_)
        if (item->view() == view) item->setBadge(count, dot);
}

void ActivityBar::paint(juce::Graphics& g)
{
    g.fillAll(background);
    g.setColour(separator);
    g.fillRect(getWidth() - 1, 0, 1, getHeight());
}

void ActivityBar::resized()
{
    int y = 2;
    for (auto& item : items_) {
        item->setBounds(0, y, width - 1, 46);
        y += 46;
    }
}

ResizeHandle::ResizeHandle(bool horizontal) : horizontal_(horizontal)
{
    setMouseCursor(horizontal ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::UpDownResizeCursor);
    setRepaintsOnMouseActivity(true);
}

void ResizeHandle::paint(juce::Graphics& g)
{
    const bool active = isMouseOverOrDragging();
    if (!active && !collapsed_) return;
    g.setColour(active ? accent.withAlpha(0.7f) : secondary.withAlpha(0.6f));
    if (horizontal_) g.fillRect(getLocalBounds().withSizeKeepingCentre(2, active ? getHeight() : juce::jmin(32, getHeight())));
    else g.fillRect(getLocalBounds().withSizeKeepingCentre(active ? getWidth() : juce::jmin(32, getWidth()), 2));
}

void ResizeHandle::mouseDown(const juce::MouseEvent&)
{
    if (onDragStart) onDragStart();
}

void ResizeHandle::mouseDrag(const juce::MouseEvent& event)
{
    if (onDrag) onDrag(horizontal_ ? event.getDistanceFromDragStartX() : event.getDistanceFromDragStartY());
}

void ResizeHandle::mouseUp(const juce::MouseEvent&)
{
    if (onDragEnd) onDragEnd();
    repaint();
}

class StatusBar::Item final : public juce::Button {
public:
    explicit Item(Icon icon) : Button({}), icon_(icon)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void setContent(const juce::String& label, const juce::String& tooltip)
    {
        if (text_ == label && getTooltip() == tooltip) return;
        text_ = label;
        setTooltip(tooltip);
        setTitle(tooltip.isEmpty() ? label : tooltip);
        repaint();
    }

    void setBusy(bool busy) { if (busy_ != busy) { busy_ = busy; repaint(); } }
    void setIcon(Icon icon) { if (icon_ != icon) { icon_ = icon; repaint(); } }
    [[nodiscard]] int preferredWidth() const
    {
        return text_.isEmpty() ? 0 : 42 + juce::GlyphArrangement::getStringWidthInt(juce::Font(bodyFont()), text_);
    }

    void paintButton(juce::Graphics& g, bool highlighted, bool down) override
    {
        if (highlighted || down) g.fillAll(hoverFill);
        const auto colour = highlighted ? workspaceColours::text : secondary;
        auto area = getLocalBounds().reduced(8, 0);
        drawIcon(g, busy_ ? Icon::refresh : icon_, area.removeFromLeft(14).toFloat().withSizeKeepingCentre(14.0f, 14.0f), colour);
        area.removeFromLeft(5);
        g.setColour(colour);
        g.setFont(bodyFont());
        g.drawText(text_, area, juce::Justification::centredLeft, true);
    }

private:
    Icon icon_;
    juce::String text_;
    bool busy_ = false;
};

StatusBar::StatusBar() : branch_(std::make_unique<Item>(Icon::branch)), sync_(std::make_unique<Item>(Icon::sync))
{
    setTitle(tr("상태 표시줄"));
    addAndMakeVisible(*branch_);
    addAndMakeVisible(*sync_);
    branch_->onClick = [this] { if (onBranch) onBranch(); };
    sync_->onClick = [this] { if (onSync) onSync(); };
    juce::Desktop::getInstance().addGlobalMouseListener(this);
}

StatusBar::~StatusBar()
{
    juce::Desktop::getInstance().removeGlobalMouseListener(this);
}

void StatusBar::setBranch(const juce::String& label, const juce::String& tooltip)
{
    branch_->setContent(label, tooltip);
    resized();
}

void StatusBar::setSync(const juce::String& label, const juce::String& tooltip, bool busy, bool publish)
{
    sync_->setContent(label, tooltip);
    sync_->setBusy(busy);
    sync_->setIcon(publish ? Icon::publish : Icon::sync);
    resized();
}

void StatusBar::setStatus(const juce::String& status)
{
    if (status_ == status) return;
    status_ = status;
    repaint();
}

void StatusBar::setRight(const juce::String& right)
{
    if (right_ == right) return;
    right_ = right;
    repaint();
}

void StatusBar::paint(juce::Graphics& g)
{
    g.fillAll(surface);
    g.setColour(separator);
    g.fillRect(0, 0, getWidth(), 1);

    auto area = getLocalBounds().withTrimmedLeft(sync_->getRight() + 8).reduced(4, 0);
    g.setFont(bodyFont());
    const auto rightWidth = juce::GlyphArrangement::getStringWidthInt(juce::Font(bodyFont()), right_) + 16;
    g.setColour(secondary);
    g.drawText(right_, area.removeFromRight(rightWidth), juce::Justification::centredRight, true);
    g.setColour(help_.isNotEmpty() ? text : secondary);
    const auto message = help_.isNotEmpty() ? help_ : status_;
    g.drawText(message.upToFirstOccurrenceOf("\n", false, false), area, juce::Justification::centredLeft, true);
}

void StatusBar::resized()
{
    auto area = getLocalBounds().withTrimmedTop(1);
    branch_->setBounds(area.removeFromLeft(branch_->preferredWidth()));
    sync_->setBounds(area.removeFromLeft(sync_->preferredWidth()));
    repaint();
}

void StatusBar::mouseMove(const juce::MouseEvent& event)
{
    updateHelp(event.eventComponent);
}

void StatusBar::mouseExit(const juce::MouseEvent& event)
{
    if (event.eventComponent != nullptr && event.eventComponent->getTopLevelComponent() == getTopLevelComponent())
        updateHelp(nullptr);
}

void StatusBar::updateHelp(juce::Component* component)
{
    juce::String help;
    if (component != nullptr && component->getTopLevelComponent() == getTopLevelComponent()) {
        for (auto* current = component; current != nullptr && current != getTopLevelComponent(); current = current->getParentComponent()) {
            if (auto* client = dynamic_cast<juce::TooltipClient*>(current)) {
                help = client->getTooltip();
                if (help.isNotEmpty()) break;
            }
        }
    }
    if (help == help_) return;
    help_ = help;
    repaint();
}

ReviewsView::ReviewsView()
{
    title_.setText(tr("리뷰"), juce::dontSendNotification);
    title_.setFont(strongFont(captionSize));
    title_.setColour(juce::Label::textColourId, secondary);
    notice_.setText(tr("협업 서버의 제품 PR과 GitHub Draft PR을 엽니다. 목록과 고정 커밋은 아래 패널에서 확인합니다."),
        juce::dontSendNotification);
    notice_.setFont(bodyFont());
    notice_.setColour(juce::Label::textColourId, secondary);
    notice_.setJustificationType(juce::Justification::topLeft);
    product_.setTooltip(tr("협업 서버에 올린 제품 PR 목록을 엽니다."));
    github_.setTooltip(tr("GitHub Draft PR을 만들거나 엽니다."));
    product_.onClick = [this] { if (onProductReviews) onProductReviews(); };
    github_.onClick = [this] { if (onGitHubReviews) onGitHubReviews(); };
    for (auto* component : std::initializer_list<juce::Component*> { &title_, &notice_, &product_, &github_ })
        addAndMakeVisible(component);
}

void ReviewsView::paint(juce::Graphics& g)
{
    g.fillAll(sidebar);
}

void ReviewsView::resized()
{
    auto area = getLocalBounds().reduced(12, 8);
    title_.setBounds(area.removeFromTop(26));
    area.removeFromTop(4);
    product_.setBounds(area.removeFromTop(controlHeight + 4));
    area.removeFromTop(6);
    github_.setBounds(area.removeFromTop(controlHeight + 4));
    area.removeFromTop(10);
    notice_.setBounds(area.removeFromTop(64));
}

}
