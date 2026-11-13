#include "SourceControlPanel.h"

#include "BranchPanel.h"
#include "GitHubReviews.h"
#include "RemoteSyncPanel.h"
#include "ReviewListPanel.h"
#include "VersionPanel.h"
#include "VersionReviewPanel.h"

#include <array>

namespace ayotbi::desktop {
namespace {

juce::String tr(const char* text) { return juce::String::fromUTF8(text); }

const std::array colours { juce::Colour(0xff62a8ff), juce::Colour(0xff54cca2), juce::Colour(0xffc099ff),
    juce::Colour(0xffffc669), juce::Colour(0xffed8c97), juce::Colour(0xff55d6e8) };
constexpr auto sidebarBackground = 0xff181818;
constexpr int maxVisibleLanes = 8;

juce::String refLabel(const std::string& refs)
{
    auto value = juce::String(refs).replace("HEAD -> ", "");
    if (value.startsWith("ayotbi/")) {
        auto parts = juce::StringArray::fromTokens(value, "/", {});
        if (parts.size() >= 4) {
            parts.removeRange(0, 3);
            value = tr("원격/") + parts.joinIntoString("/");
        }
    }
    return value;
}

}

SourceControlPanel::SourceControlPanel(DesktopController& controller) : controller_(controller), graph_(tr("Git 커밋 그래프"), this)
{
    rail_.setTitle(tr("소스 제어 사이드바"));
    rail_.setTooltip(tr("소스 제어 접기·펼치기"));
    rail_.setColour(juce::TextButton::buttonColourId, juce::Colours::transparentBlack);
    rail_.onClick = [this] { toggle(); };
    refresh_.setButtonText(tr("새로고침"));
    branch_.setButtonText(tr("브랜치"));
    commit_.setButtonText(tr("커밋…"));
    sync_.setButtonText(tr("동기화"));
    review_.setButtonText(tr("협업 리뷰"));
    changes_.setButtonText(tr("▾  변경 사항"));
    graphHeader_.setButtonText(tr("▾  그래프"));
    title_.setText(tr("소스 제어"), juce::dontSendNotification);
    title_.setFont(juce::Font(juce::FontOptions(14.0f, juce::Font::bold)));
    changeRow_.setFont(juce::Font(juce::FontOptions(13.0f)));
    changeRow_.setJustificationType(juce::Justification::centredLeft);
    changeRow_.setMinimumHorizontalScale(0.9f);
    status_.setFont(juce::Font(juce::FontOptions(12.0f)));
    status_.setColour(juce::Label::textColourId, juce::Colour(0xffa3a3a3));
    addAndMakeVisible(compareChanges_);
    addAndMakeVisible(github_);
    addAndMakeVisible(graphReference_);
    addAndMakeVisible(graphSearch_);
    addAndMakeVisible(moreCommits_);
    graphReference_.setTitle(tr("그래프 브랜치 필터"));
    graphReference_.onChange = [this] {
        const auto index = graphReference_.getSelectedId() - 2;
        if (index >= 0 && index < static_cast<int>(references_.size()))
            controller_.selectVersionGraphReference(references_[static_cast<std::size_t>(index)].name);
        else if (graphReference_.getSelectedId() == 1)
            controller_.selectVersionGraphReference({});
    };
    graphSearch_.setTitle(tr("불러온 커밋 검색"));
    graphSearch_.setTextToShowWhenEmpty(tr("메시지·작성자·SHA 검색"), juce::Colour(0xffa3a3a3));
    graphSearch_.onTextChange = [this] { searchGraph(false); };
    graphSearch_.onReturnKey = [this] { searchGraph(true); };
    moreCommits_.onClick = [this] { controller_.loadMoreVersions(); };
    graph_.setRowHeight(31);
    graph_.setColour(juce::ListBox::backgroundColourId, juce::Colour(sidebarBackground));
    graph_.setTitle(tr("Git 커밋 그래프"));
    for (auto* component : std::array<juce::Component*, 12>{ &rail_, &refresh_, &branch_, &commit_, &sync_, &review_,
        &changes_, &graphHeader_, &title_, &changeRow_, &status_, &graph_ })
        addAndMakeVisible(component);
    for (auto* button : { &refresh_, &branch_, &sync_, &review_, &changes_, &graphHeader_ })
        button->setColour(juce::TextButton::buttonColourId, juce::Colour(0xff252526));
    commit_.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff0078d4));

    refresh_.onClick = [this] { controller_.refreshVersions(); };
    branch_.onClick = [this] { if (onOpenPanel) onOpenPanel(createBranchPanel(controller_)); };
    commit_.onClick = [this] { if (onOpenPanel) onOpenPanel(createVersionPanel(controller_)); };
    sync_.onClick = [this] { if (onOpenPanel) onOpenPanel(createRemoteSyncPanel(controller_)); };
    review_.onClick = [this] { if (onOpenPanel) onOpenPanel(createReviewListPanel(controller_)); };
    github_.onClick = [this] { if (onOpenPanel) onOpenPanel(createGitHubReviewsPanel(controller_)); };
    compareChanges_.onClick = [this] {
        if (!onOpenPanel) return;

        controller_.compareWorkingVersion();
        onOpenPanel(createVersionReviewPanel(controller_, {}));
    };
    changes_.onClick = [this] {
        showChanges_ = !showChanges_;
        changes_.setButtonText(tr(showChanges_ ? "▾  변경 사항" : "▸  변경 사항"));
        resized();
    };
    graphHeader_.onClick = [this] {
        showGraph_ = !showGraph_;
        graphHeader_.setButtonText(tr(showGraph_ ? "▾  그래프" : "▸  그래프"));
        resized();
    };

    startTimerHz(5);
}

SourceControlPanel::~SourceControlPanel()
{
    stopTimer();
    graph_.setModel(nullptr);
}

void SourceControlPanel::toggle()
{
    setExpanded(!expanded_);
}

void SourceControlPanel::setExpanded(bool expanded)
{
    if (expanded_ == expanded) return;
    expanded_ = expanded;
    if (onToggle) onToggle();
    resized();
    repaint();
}

void SourceControlPanel::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colour(sidebarBackground));
    g.setColour(juce::Colour(0xff1f1f1f));
    g.fillRect(0, 0, 44, getHeight());
    g.setColour(juce::Colour(0xff303030));
    g.fillRect(43, 0, 1, getHeight());
    g.fillRect(getWidth() - 1, 0, 1, getHeight());

    if (expanded_) {
        g.setColour(juce::Colour(0xff0078d4));
        g.fillRect(0, 12, 2, 38);
    }

    g.setColour(juce::Colour(expanded_ ? 0xffededed : 0xffa5a5a5));
    juce::Path lines;
    lines.startNewSubPath(16.0f, 23.0f);
    lines.lineTo(16.0f, 36.0f);
    lines.startNewSubPath(28.0f, 24.0f);
    lines.cubicTo(28.0f, 34.0f, 18.0f, 31.0f, 16.0f, 34.0f);
    g.strokePath(lines, juce::PathStrokeType(1.55f));
    for (const auto& [x, y] : std::array{ std::pair{16.0f, 22.0f}, std::pair{28.0f, 22.0f}, std::pair{16.0f, 39.0f} })
        g.drawEllipse(x - 3.0f, y - 3.0f, 6.0f, 6.0f, 1.55f);
}

void SourceControlPanel::resized()
{
    rail_.setBounds(0, 10, 43, 42);
    for (auto* component : std::array<juce::Component*, 9>{ &refresh_, &branch_, &commit_, &sync_, &review_,
        &changes_, &graphHeader_, &title_, &status_ })
        component->setVisible(expanded_);
    graph_.setVisible(expanded_ && showGraph_);
    graphReference_.setVisible(expanded_ && showGraph_);
    graphSearch_.setVisible(expanded_ && showGraph_);
    moreCommits_.setVisible(expanded_ && showGraph_ && controller_.versionGraph().hasMore);
    changeRow_.setVisible(expanded_ && showChanges_);
    compareChanges_.setVisible(expanded_ && showChanges_);
    github_.setVisible(expanded_);
    if (!expanded_) return;

    auto pane = getLocalBounds().withTrimmedLeft(44).reduced(10, 9);
    auto heading = pane.removeFromTop(32);
    refresh_.setBounds(heading.removeFromRight(73).reduced(1, 3));
    title_.setBounds(heading);
    auto toolbar = pane.removeFromTop(33);
    const auto third = toolbar.getWidth() / 3;
    branch_.setBounds(toolbar.removeFromLeft(third).reduced(1, 3));
    sync_.setBounds(toolbar.removeFromLeft(third).reduced(1, 3));
    review_.setBounds(toolbar.reduced(1, 3));
    auto actions = pane.removeFromTop(37);
    github_.setBounds(actions.removeFromRight(104).reduced(1, 3));
    commit_.setBounds(actions.reduced(1, 3));
    pane.removeFromTop(8);
    changes_.setBounds(pane.removeFromTop(29));
    if (showChanges_) {
        changeRow_.setBounds(pane.removeFromTop(48).reduced(5, 0));
        compareChanges_.setBounds(pane.removeFromTop(29).reduced(1, 2));
    }
    graphHeader_.setBounds(pane.removeFromTop(29));
    status_.setBounds(pane.removeFromBottom(48));
    if (showGraph_) {
        graphReference_.setBounds(pane.removeFromTop(28).reduced(1, 2));
        graphSearch_.setBounds(pane.removeFromTop(28).reduced(1, 2));
        if (moreCommits_.isVisible()) moreCommits_.setBounds(pane.removeFromBottom(30).reduced(1, 2));
    }
    graph_.setBounds(pane);
}

void SourceControlPanel::timerCallback()
{
    if (!expanded_ || !isShowing()) return;

    const bool ready = !controller_.busy() && !controller_.inputActive() && !controller_.editingLocked();
    const auto folder = controller_.folder();
    if (ready && loadedFolder_ != folder && folder.getChildFile("project.json").existsAsFile()) {
        loadedFolder_ = folder;
        if (!controller_.versionRepository() && folder.getChildFile(".git").exists()) controller_.refreshVersions();
    }

    const auto& repository = controller_.versionRepository();
    const bool initialised = repository && repository->initialised;
    refresh_.setEnabled(ready);
    branch_.setEnabled(ready && initialised && repository->head.has_value());
    commit_.setEnabled(ready);
    branch_.setButtonText(initialised ? juce::String(repository->branch) : tr("브랜치"));
    commit_.setButtonText(initialised ? tr("커밋…") : tr("버전 저장소…"));
    const bool unsaved = controller_.dirty();
    const bool unrecorded = initialised && controller_.storedDocumentHash() != repository->committedSourceHash;
    const bool changed = unsaved || unrecorded;
    auto summary = unsaved ? tr("미저장 편집") : tr("미저장 편집 없음");
    if (initialised) summary += unrecorded ? tr("\n저장본에 미기록 변경 있음") : tr("\n저장본과 HEAD 일치");
    changeRow_.setText(summary, juce::dontSendNotification);
    compareChanges_.setEnabled(ready && initialised && repository->head.has_value());
    changeRow_.setColour(juce::Label::textColourId, juce::Colour(changed ? 0xffe2be78 : 0xffaaaaaa));
    status_.setText(controller_.versionStatus(), juce::dontSendNotification);

    const auto& page = controller_.versionGraph();
    graphReference_.setEnabled(ready && !page.references.empty());
    moreCommits_.setEnabled(ready && page.hasMore);
    if (moreCommits_.isVisible() != (showGraph_ && page.hasMore)) resized();

    if (references_ != page.references || graphReference_.getNumItems() == 0) {
        references_ = page.references;
        graphReference_.clear(juce::dontSendNotification);
        graphReference_.addItem(tr("모든 브랜치"), 1);
        for (std::size_t index = 0; index < references_.size(); ++index) {
            const auto name = juce::String::fromUTF8(references_[index].name.c_str());
            graphReference_.addItem(name.startsWith("refs/heads/") ? name.substring(11) : name.substring(13),
                static_cast<int>(index) + 2);
        }
    }
    const auto& reference = controller_.versionGraphReference();
    const auto active = std::find_if(references_.begin(), references_.end(), [&](const auto& entry) { return entry.name == reference; });
    graphReference_.setSelectedId(active == references_.end() ? 1 : static_cast<int>(active - references_.begin()) + 2,
        juce::dontSendNotification);

    const auto& fresh = page.entries;
    if (commits_ != fresh) {
        const int selected = graph_.getSelectedRow();
        const auto commit = selected >= 0 && selected < getNumRows() ? commits_[static_cast<std::size_t>(selected)].commit : std::string {};
        commits_ = fresh;
        refreshGraph();
        graph_.updateContent();
        const auto found = std::find_if(commits_.begin(), commits_.end(), [&](const auto& entry) { return entry.commit == commit; });
        if (found == commits_.end()) graph_.deselectAllRows();
        else graph_.selectRow(static_cast<int>(found - commits_.begin()));
        if (!graphSearch_.getText().trim().isEmpty() && found == commits_.end()) searchGraph(false);
        graph_.repaint();
    }
}

void SourceControlPanel::searchGraph(bool next)
{
    const auto query = graphSearch_.getText().trim();
    const int count = getNumRows();
    if (query.isEmpty() || count == 0) return;

    const int start = next ? graph_.getSelectedRow() + 1 : 0;
    for (int offset = 0; offset < count; ++offset) {
        const int index = (start + offset) % count;
        const auto& commit = commits_[static_cast<std::size_t>(index)];
        if (!getNameForRow(index).containsIgnoreCase(query) && !juce::String(commit.commit).containsIgnoreCase(query)) continue;

        graph_.selectRow(index);
        graph_.scrollToEnsureRowIsOnscreen(index);
        return;
    }
    graph_.deselectAllRows();
}

void SourceControlPanel::refreshGraph()
{
    struct Lane { std::string target; int colour; };
    std::vector<Lane> active;
    int nextColour = 0;
    rows_.clear();
    rows_.reserve(commits_.size());

    for (const auto& commit : commits_) {
        const auto found = std::find_if(active.begin(), active.end(), [&](const Lane& lane) { return lane.target == commit.commit; });
        const auto incoming = active;
        int index = static_cast<int>(std::distance(active.begin(), found));
        if (found == active.end()) active.push_back({ commit.commit, nextColour++ });
        const auto current = active[static_cast<std::size_t>(index)];
        active.erase(active.begin() + index);

        GraphRow row;
        row.lane = index;
        row.colour = current.colour;
        int insertion = index;
        for (std::size_t i = 0; i < commit.parents.size(); ++i) {
            const auto& parent = commit.parents[i];
            const auto existing = std::find_if(active.begin(), active.end(), [&](const Lane& lane) { return lane.target == parent; });
            if (existing == active.end()) active.insert(active.begin() + insertion++, { parent, i == 0 ? current.colour : nextColour++ });
        }
        for (std::size_t i = 0; i < incoming.size(); ++i) {
            if (incoming[i].target == commit.commit) {
                row.incoming.push_back({ static_cast<int>(i), index, current.colour });
                continue;
            }

            const auto lane = std::find_if(active.begin(), active.end(), [&](const Lane& candidate) { return candidate.target == incoming[i].target; });
            const auto next = static_cast<int>(std::distance(active.begin(), lane));
            row.incoming.push_back({ static_cast<int>(i), static_cast<int>(i), incoming[i].colour });
            row.outgoing.push_back({ static_cast<int>(i), next, incoming[i].colour });
        }
        for (const auto& parent : commit.parents) {
            const auto lane = std::find_if(active.begin(), active.end(), [&](const Lane& candidate) { return candidate.target == parent; });
            row.outgoing.push_back({ index, static_cast<int>(std::distance(active.begin(), lane)), lane->colour });
        }

        row.width = std::max({ index + 1, static_cast<int>(incoming.size()), static_cast<int>(active.size()) });
        rows_.push_back(std::move(row));
    }
}

int SourceControlPanel::getNumRows() { return static_cast<int>(commits_.size()); }

juce::String SourceControlPanel::getNameForRow(int index)
{
    if (index < 0 || index >= getNumRows()) return {};
    const auto& commit = commits_[static_cast<std::size_t>(index)];
    return juce::String(commit.subject) + " · " + juce::String(commit.commit.substr(0, 8)) + " · " + juce::String(commit.author);
}

void SourceControlPanel::paintListBoxItem(int index, juce::Graphics& g, int width, int height, bool selected)
{
    if (index < 0 || index >= getNumRows()) return;
    const auto& row = rows_[static_cast<std::size_t>(index)];
    const auto& commit = commits_[static_cast<std::size_t>(index)];
    if (selected) g.fillAll(juce::Colour(0xff273544));

    const auto x = [](int lane) { return 10.0f + 12.0f * static_cast<float>(std::min(lane, maxVisibleLanes - 1)); };
    const auto y = static_cast<float>(height) / 2.0f;
    const auto colour = [](int indexValue) { return colours[static_cast<std::size_t>(indexValue) % colours.size()]; };
    const auto draw = [&](const GraphLink& link, float start, float end) {
        juce::Path line;
        line.startNewSubPath(x(link.begin), start);
        const auto half = (start + end) / 2.0f;
        line.cubicTo(x(link.begin), half, x(link.end), half, x(link.end), end);
        g.setColour(colour(link.colour));
        g.strokePath(line, juce::PathStrokeType(1.45f));
    };
    for (const auto& link : row.incoming) draw(link, 0.0f, y);
    for (const auto& link : row.outgoing) draw(link, y, static_cast<float>(height));

    g.setColour(colour(row.colour));
    g.fillEllipse(x(row.lane) - 4.0f, y - 4.0f, 8.0f, 8.0f);
    const int textX = 18 + 12 * std::min(row.width, maxVisibleLanes);
    const auto ref = refLabel(commit.references);
    const int labelWidth = ref.isEmpty() ? 0 : std::min(89, std::max(0, width - textX - 86));
    g.setColour(juce::Colour(0xffe5e5e5));
    g.setFont(juce::FontOptions(12.5f));
    g.drawText(juce::String(commit.subject), textX, 1, std::max(0, width - textX - labelWidth - 4), height - 2,
        juce::Justification::centredLeft, true);
    if (labelWidth > 0) {
        g.setColour(juce::Colour(0xff253950));
        g.fillRoundedRectangle(static_cast<float>(width - labelWidth), y - 8.0f, static_cast<float>(labelWidth - 3), 16.0f, 3.0f);
        g.setColour(juce::Colour(0xffa5d2ff));
        g.setFont(juce::FontOptions(10.5f));
        g.drawText(ref, width - labelWidth + 4, 0, labelWidth - 10, height, juce::Justification::centredLeft, true);
    }
}

void SourceControlPanel::listBoxItemDoubleClicked(int index, const juce::MouseEvent&) { compare(index); }

void SourceControlPanel::compare(int index)
{
    if (index < 0 || index >= getNumRows() || controller_.busy() || controller_.inputActive()) return;
    const auto& commit = commits_[static_cast<std::size_t>(index)];
    if (commit.parents.empty()) return;

    const auto compareParent = [safe = juce::Component::SafePointer(this), head = commit.commit](const std::string& parent) {
        if (!safe || !safe->onOpenPanel || safe->controller_.busy()) return;

        safe->controller_.compareVersions(parent, head);
        safe->onOpenPanel(createVersionReviewPanel(safe->controller_, {}));
    };

    if (commit.parents.size() == 1) {
        compareParent(commit.parents.front());
        return;
    }

    juce::PopupMenu menu;
    for (std::size_t index = 0; index < commit.parents.size(); ++index) {
        const auto parent = commit.parents[index];
        menu.addItem(tr("부모 ") + juce::String(index + 1) + " · " + juce::String(parent.substr(0, 12)),
            [compareParent, parent] { compareParent(parent); });
    }
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(graph_));
}

}
