#include "WorkspaceLayouts.h"
#include "Workspace.h"
#include "QuickPick.h"

#include <cmath>
#include <map>

namespace ayotbi::desktop {
namespace {

juce::String tr(const char* value) { return juce::String::fromUTF8(value); }
constexpr auto settingKey = "namedWorkspaceLayouts";
using NamedLayouts = std::map<juce::String, WorkspaceLayout>;

const juce::Displays::Display* selectDisplay(const SavedWindowPlacement& window,
    const juce::Array<juce::Displays::Display>& displays)
{
    const juce::Displays::Display* primary = nullptr;
    const juce::Displays::Display* matching = nullptr;
    bool ambiguous = false;
    for (const auto& display : displays) {
        if (display.isMain) primary = &display;
        if (display.totalArea == window.displayBounds && display.scale == window.displayScale) return &display;

        if (display.totalArea.getWidth() == window.displayBounds.getWidth()
            && display.totalArea.getHeight() == window.displayBounds.getHeight() && display.scale == window.displayScale) {
            if (matching) ambiguous = true;
            matching = &display;
        }
    }

    if (!window.primary && matching && !ambiguous) return matching;
    return primary ? primary : displays.isEmpty() ? nullptr : &displays.getReference(0);
}

NamedLayouts readLayouts(const juce::PropertiesFile& settings)
{
    NamedLayouts result;
    const auto values = juce::JSON::parse(settings.getValue(settingKey));
    const auto* records = values.getArray();
    if (!records) return result;

    for (const auto& entry : *records) {
        const auto name = entry.getProperty("name", {}).toString().trim();
        if (const auto layout = decodeWorkspaceLayout(entry.getProperty("layout", {})); layout && name.isNotEmpty())
            result.try_emplace(name, *layout);
    }

    return result;
}

void writeLayouts(juce::PropertiesFile& settings, const NamedLayouts& layouts)
{
    juce::Array<juce::var> records;
    for (const auto& [name, layout] : layouts) {
        juce::DynamicObject::Ptr entry = new juce::DynamicObject;
        entry->setProperty("name", name);
        entry->setProperty("layout", encodeWorkspaceLayout(layout));
        records.add(juce::var(entry.get()));
    }

    settings.setValue(settingKey, juce::JSON::toString(juce::var(std::move(records)), true));
    settings.saveIfNeeded();
}

}

juce::var encodeWorkspaceLayout(const WorkspaceLayout& layout)
{
    juce::DynamicObject::Ptr value = new juce::DynamicObject;
    value->setProperty("version", 1);
    value->setProperty("sidebar", static_cast<int>(layout.sidebar));
    value->setProperty("lastSidebar", static_cast<int>(layout.lastSidebar));
    value->setProperty("sidebarWidth", layout.sidebarWidth);
    value->setProperty("detailHeight", layout.detailHeight);
    value->setProperty("detailTab", layout.detailTab);
    value->setProperty("detailOpen", layout.detailOpen);
    value->setProperty("zoom", layout.zoom);
    value->setProperty("scrollX", layout.timelineScroll.x);
    value->setProperty("scrollY", layout.timelineScroll.y);
    value->setProperty("windowBounds", layout.window.windowBounds.toString());
    value->setProperty("displayBounds", layout.window.displayBounds.toString());
    value->setProperty("displayScale", layout.window.displayScale);
    value->setProperty("primary", layout.window.primary);
    return juce::var(value.get());
}

std::optional<WorkspaceLayout> decodeWorkspaceLayout(const juce::var& value)
{
    if (value.getProperty("version", 0) != juce::var(1)) return std::nullopt;

    WorkspaceLayout layout;
    const auto sidebar = static_cast<int>(value.getProperty("sidebar", 1));
    const auto lastSidebar = static_cast<int>(value.getProperty("lastSidebar", 1));
    if (sidebar < 0 || sidebar > static_cast<int>(SidebarView::reviews)
        || lastSidebar < 1 || lastSidebar > static_cast<int>(SidebarView::reviews)) return std::nullopt;

    layout.sidebar = static_cast<SidebarView>(sidebar);
    layout.lastSidebar = static_cast<SidebarView>(lastSidebar);
    layout.sidebarWidth = juce::jlimit(1, 480, static_cast<int>(value.getProperty("sidebarWidth", layout.sidebarWidth)));
    layout.detailHeight = juce::jlimit(140, 2160, static_cast<int>(value.getProperty("detailHeight", layout.detailHeight)));
    layout.detailTab = static_cast<int>(value.getProperty("detailTab", 0));
    if (layout.detailTab < 0 || layout.detailTab > static_cast<int>(Workspace::DetailTab::takes)) return std::nullopt;

    layout.detailOpen = static_cast<bool>(value.getProperty("detailOpen", false));
    layout.zoom = static_cast<double>(value.getProperty("zoom", layout.zoom));
    if (!std::isfinite(layout.zoom) || layout.zoom <= 0) return std::nullopt;

    layout.timelineScroll.x = juce::jmax(0, static_cast<int>(value.getProperty("scrollX", 0)));
    layout.timelineScroll.y = juce::jmax(0, static_cast<int>(value.getProperty("scrollY", 0)));
    layout.window.windowBounds = juce::Rectangle<int>::fromString(value.getProperty("windowBounds", {}).toString());
    layout.window.displayBounds = juce::Rectangle<int>::fromString(value.getProperty("displayBounds", {}).toString());
    layout.window.displayScale = static_cast<double>(value.getProperty("displayScale", 1.0));
    layout.window.primary = static_cast<bool>(value.getProperty("primary", false));
    if (!std::isfinite(layout.window.displayScale) || layout.window.displayScale <= 0) return std::nullopt;

    return layout;
}

juce::Rectangle<int> restoreWorkspaceWindow(const SavedWindowPlacement& window,
    const juce::Array<juce::Displays::Display>& displays)
{
    if (window.windowBounds.isEmpty()) return {};

    const auto* display = selectDisplay(window, displays);
    if (!display || display->userArea.isEmpty()) return {};

    const auto area = display->userArea;
    const auto width = juce::jmin(window.windowBounds.getWidth(), area.getWidth());
    const auto height = juce::jmin(window.windowBounds.getHeight(), area.getHeight());
    const auto position = display->totalArea.getPosition() + (window.windowBounds.getPosition() - window.displayBounds.getPosition());

    return { juce::jlimit(area.getX(), area.getRight() - width, position.x),
        juce::jlimit(area.getY(), area.getBottom() - height, position.y), width, height };
}

WorkspaceLayout Workspace::captureWorkspaceLayout() const
{
    WorkspaceLayout layout;
    layout.sidebar = sidebarView_;
    layout.lastSidebar = lastSidebarView_;
    layout.sidebarWidth = sidebarWidth_;
    layout.detailHeight = detailHeight_ >= 140 ? detailHeight_ : lastDetailHeight_;
    layout.detailOpen = detailHeight_ > 0 && (isDetailTab(activeTab_) || activeTab_ == &takes_);
    const auto* detail = layout.detailOpen ? activeTab_ : lastDetailTab_;
    if (detail == &plugins_) layout.detailTab = static_cast<int>(DetailTab::device);
    else if (detail == &mixer_) layout.detailTab = static_cast<int>(DetailTab::mixer);
    else if (detail == &automation_) layout.detailTab = static_cast<int>(DetailTab::automation);
    else if (detail == &takes_) layout.detailTab = static_cast<int>(DetailTab::takes);

    layout.zoom = timeline_.zoom();
    layout.timelineScroll = viewport_.getViewPosition();
    if (const auto* window = findParentComponentOfClass<juce::DocumentWindow>()) {
        const auto bounds = window->getBounds();
        const auto& displays = juce::Desktop::getInstance().getDisplays();
        if (const auto* display = displays.getDisplayForRect(bounds))
            layout.window = { bounds, display->totalArea, display->scale, display->isMain };
    }

    return layout;
}

void Workspace::applyWorkspaceLayout(const WorkspaceLayout& layout)
{
    if (auto* window = findParentComponentOfClass<juce::DocumentWindow>()) {
        const auto& displays = juce::Desktop::getInstance().getDisplays();
        const auto bounds = restoreWorkspaceWindow(layout.window, displays.displays);
        if (!bounds.isEmpty()) {
            if (window->isFullScreen()) window->setFullScreen(false);
            window->setBounds(bounds);
        }
    }

    sidebarWidth_ = layout.sidebarWidth;
    detailHeight_ = lastDetailHeight_ = layout.detailHeight;
    showSidebar(layout.sidebar);
    lastSidebarView_ = layout.lastSidebar;
    const auto detail = static_cast<DetailTab>(layout.detailTab);
    switch (detail) {
        case DetailTab::clip: lastDetailTab_ = &clipTab_; break;
        case DetailTab::device: lastDetailTab_ = &plugins_; break;
        case DetailTab::mixer: lastDetailTab_ = &mixer_; break;
        case DetailTab::automation: lastDetailTab_ = &automation_; break;
        case DetailTab::takes: lastDetailTab_ = &takes_; break;
    }

    if (layout.detailOpen) openDetail(detail);
    else {
        detailDismissed_ = true;
        closeTool();
    }

    timeline_.setZoom(layout.zoom);
    resized();
    viewport_.setViewPosition(layout.timelineScroll);
    storeLayoutPreferences();
    storeProjectPreferences();
    repaint();
}

void Workspace::showWorkspaceLayouts()
{
    const auto layouts = readLayouts(*preferences_.getUserSettings());
    std::vector<QuickPickItem> items;
    items.push_back({ tr("현재 화면 세트 저장"), {}, {}, [this] { saveWorkspaceLayout(); } });
    items.push_back({ tr("저장한 화면 세트 삭제"), {}, {}, [this] { chooseLayoutToDelete(); }, false, !layouts.empty() });
    items.push_back({ tr("저장한 화면 세트 열기"), {}, {}, {}, true });
    for (const auto& [name, layout] : layouts)
        items.push_back({ name, {}, {}, [this, name, layout] {
            applyWorkspaceLayout(layout);
            showStatus(tr("화면 세트를 열었습니다. · ") + name);
        } });

    QuickPick::show(*this, tr("작업 화면 세트"), std::move(items));
}

void Workspace::saveWorkspaceLayout()
{
    const auto captured = captureWorkspaceLayout();
    const auto safe = juce::Component::SafePointer(this);
    QuickPick::ask(*this, tr("화면 세트 이름"), tr("같은 이름을 입력하면 저장한 화면 세트를 갱신합니다."),
        [safe, captured](const juce::String& input) {
            if (!safe) return;

            const auto name = input.trim();
            auto* settings = safe->preferences_.getUserSettings();
            auto layouts = readLayouts(*settings);
            layouts.insert_or_assign(name, captured);
            writeLayouts(*settings, layouts);
            safe->showStatus(tr("화면 세트를 저장했습니다. · ") + name);
        }, [](const juce::String& input) {
            return input.trim().isEmpty() ? tr("화면 세트 이름을 입력하세요.") : juce::String {};
        });
}

void Workspace::chooseLayoutToDelete()
{
    const auto layouts = readLayouts(*preferences_.getUserSettings());
    std::vector<QuickPickItem> items;
    for (const auto& [name, layout] : layouts) {
        (void)layout;
        items.push_back({ name, {}, {}, [this, name] {
            auto* settings = preferences_.getUserSettings();
            auto current = readLayouts(*settings);
            current.erase(name);
            writeLayouts(*settings, current);
            showStatus(tr("화면 세트를 삭제했습니다. · ") + name);
        } });
    }

    if (!items.empty()) QuickPick::show(*this, tr("삭제할 화면 세트"), std::move(items));
}

}
