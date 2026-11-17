#include "QuickPick.h"

namespace ayotbi::desktop {
namespace {

using namespace workspaceColours;

constexpr int itemHeight = 24;
constexpr int maximumRows = 12;

}

QuickPick::QuickPick(const juce::String& placeholder, std::vector<QuickPickItem> items) : items_(std::move(items))
{
    setTitle(placeholder);
    input_.setTextToShowWhenEmpty(placeholder, disabled);
    input_.setFont(juce::Font(labelFont()));
    input_.setIndents(8, 6);
    input_.addListener(this);
    input_.setTitle(placeholder);
    input_.onKey = [this](const juce::KeyPress& key) {
        if (key == juce::KeyPress::upKey || key == juce::KeyPress::downKey) return keyPressed(key);
        return false;
    };
    list_.setModel(this);
    list_.setRowHeight(itemHeight);
    list_.setColour(juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
    list_.setWantsKeyboardFocus(false);
    prompt_.setFont(bodyFont());
    prompt_.setColour(juce::Label::textColourId, secondary);
    addAndMakeVisible(input_);
    addAndMakeVisible(list_);
    addChildComponent(prompt_);
    filter();
    juce::Desktop::getInstance().addFocusChangeListener(this);
}

QuickPick::~QuickPick()
{
    juce::Desktop::getInstance().removeFocusChangeListener(this);
    list_.setModel(nullptr);
}

void QuickPick::show(juce::Component& host, const juce::String& placeholder, std::vector<QuickPickItem> items)
{
    closeAll(host);
    auto* pick = new QuickPick(placeholder, std::move(items));
    host.addAndMakeVisible(pick);
    pick->place();
    pick->toFront(true);
    pick->input_.grabKeyboardFocus();
}

void QuickPick::ask(juce::Component& host, const juce::String& placeholder, const juce::String& prompt,
    std::function<void(const juce::String&)> accept, std::function<juce::String(const juce::String&)> validate)
{
    closeAll(host);
    auto* pick = new QuickPick(placeholder, {});
    pick->acceptText_ = std::move(accept);
    pick->validate_ = std::move(validate);
    pick->promptText_ = prompt;
    pick->prompt_.setText(prompt, juce::dontSendNotification);
    pick->prompt_.setVisible(true);
    host.addAndMakeVisible(pick);
    pick->place();
    pick->toFront(true);
    pick->input_.grabKeyboardFocus();
}

void QuickPick::closeAll(juce::Component& host)
{
    for (int index = host.getNumChildComponents(); --index >= 0;)
        if (auto* pick = dynamic_cast<QuickPick*>(host.getChildComponent(index))) {
            pick->closing_ = true;
            delete pick;
        }
}

void QuickPick::place()
{
    auto* host = getParentComponent();
    if (host == nullptr) return;
    const auto width = juce::jmin(620, host->getWidth() - 40);
    const auto rows = acceptText_ ? 0 : juce::jmin(maximumRows, getNumRows());
    const auto height = 12 + controlHeight + 8 + (acceptText_ ? 24 : juce::jmax(1, rows) * itemHeight) + 8;
    setBounds((host->getWidth() - width) / 2, 72, width, height);
}

void QuickPick::paint(juce::Graphics& g)
{
    const auto area = getLocalBounds().toFloat();
    g.setColour(juce::Colours::black.withAlpha(0.35f));
    g.fillRoundedRectangle(area.translated(0.0f, 3.0f), 6.0f);
    g.setColour(surface);
    g.fillRoundedRectangle(area, 6.0f);
    g.setColour(separator);
    g.drawRoundedRectangle(area.reduced(0.5f), 6.0f, 1.0f);
    if (!acceptText_ && visible_.empty()) {
        g.setColour(secondary);
        g.setFont(bodyFont());
        g.drawText(juce::String::fromUTF8("일치하는 항목이 없습니다."), list_.getBounds().reduced(10, 0), juce::Justification::centredLeft);
    }
}

void QuickPick::resized()
{
    auto area = getLocalBounds().reduced(6);
    input_.setBounds(area.removeFromTop(controlHeight + 6));
    area.removeFromTop(4);
    if (acceptText_) prompt_.setBounds(area.removeFromTop(24));
    list_.setBounds(area);
}

void QuickPick::filter()
{
    const auto query = input_.getText().trim();
    visible_.clear();
    for (std::size_t index = 0; index < items_.size(); ++index) {
        const auto& item = items_[index];
        if (item.separator) {
            if (query.isEmpty()) visible_.push_back(index);
            continue;
        }
        if (query.isEmpty() || item.label.containsIgnoreCase(query) || item.description.containsIgnoreCase(query))
            visible_.push_back(index);
    }
    list_.updateContent();
    list_.selectRow(selectableFrom(0, 1));
    if (acceptText_ && validate_) {
        const auto problem = validate_(input_.getText());
        prompt_.setColour(juce::Label::textColourId, problem.isEmpty() ? secondary : gitConflict);
        prompt_.setText(problem.isNotEmpty() ? problem : promptText_, juce::dontSendNotification);
    }
    place();
    repaint();
}

int QuickPick::selectableFrom(int row, int direction) const
{
    for (int index = row; index >= 0 && index < static_cast<int>(visible_.size()); index += direction) {
        const auto& item = items_[visible_[static_cast<std::size_t>(index)]];
        if (!item.separator && item.enabled) return index;
    }
    return -1;
}

bool QuickPick::keyPressed(const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey) { dismiss(); return true; }
    const auto current = list_.getSelectedRow();
    if (key == juce::KeyPress::downKey || key == juce::KeyPress::upKey) {
        const auto direction = key == juce::KeyPress::downKey ? 1 : -1;
        const auto next = selectableFrom(current + direction, direction);
        if (next >= 0) {
            list_.selectRow(next);
            list_.scrollToEnsureRowIsOnscreen(next);
        }
        return true;
    }
    return false;
}

void QuickPick::accept(int row)
{
    if (acceptText_) {
        const auto typed = input_.getText().trim();
        if (typed.isEmpty() || (validate_ && validate_(typed).isNotEmpty())) return;
        auto done = acceptText_;
        dismiss();
        done(typed);
        return;
    }
    if (row < 0 || row >= getNumRows()) return;
    const auto& item = items_[visible_[static_cast<std::size_t>(row)]];
    if (item.separator || !item.enabled) return;
    auto run = item.run;
    dismiss();
    if (run) run();
}

void QuickPick::dismiss()
{
    if (closing_) return;
    closing_ = true;
    setVisible(false);
    juce::MessageManager::callAsync([safe = juce::Component::SafePointer(this)] { delete safe.getComponent(); });
}

void QuickPick::globalFocusChanged(juce::Component* focused)
{
    if (closing_ || focused == nullptr) return;
    if (focused != this && !isParentOf(focused)) dismiss();
}

void QuickPick::paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected)
{
    if (row < 0 || row >= getNumRows()) return;
    const auto& item = items_[visible_[static_cast<std::size_t>(row)]];
    if (item.separator) {
        g.setColour(separator);
        g.fillRect(8, height / 2, width - 16, 1);
        g.setColour(secondary);
        g.setFont(captionFont());
        const auto labelWidth = juce::GlyphArrangement::getStringWidthInt(juce::Font(captionFont()), item.label) + 12;
        g.setColour(surface);
        g.fillRect(width - labelWidth - 12, 0, labelWidth, height);
        g.setColour(secondary);
        g.drawText(item.label, width - labelWidth - 12, 0, labelWidth, height, juce::Justification::centred);
        return;
    }
    if (selected) {
        g.setColour(selectionFill);
        g.fillRoundedRectangle(juce::Rectangle<int>(width, height).reduced(4, 1).toFloat(), 3.0f);
    }
    auto area = juce::Rectangle<int>(width, height).reduced(12, 0);
    g.setColour(item.enabled ? workspaceColours::text : disabled);
    g.setFont(labelFont());
    const auto labelWidth = juce::jmin(area.getWidth(), juce::GlyphArrangement::getStringWidthInt(juce::Font(labelFont()), item.label) + 10);
    g.drawText(item.label, area.removeFromLeft(labelWidth), juce::Justification::centredLeft, true);
    g.setColour(secondary);
    g.setFont(bodyFont());
    g.drawText(item.description, area, juce::Justification::centredLeft, true);
}

void QuickPick::listBoxItemClicked(int row, const juce::MouseEvent&)
{
    accept(row);
}

}
