#include "SourceControlPanel.h"

#include "BranchPanel.h"
#include "CollaborationPanel.h"
#include "GitHubReviews.h"
#include "RemoteSyncPanel.h"
#include "ReviewListPanel.h"
#include "VersionPanel.h"
#include "VersionReviewPanel.h"
#include "WorkspaceColours.h"
#include "Workspace.h"
#include "QuickPick.h"
#include "collaboration/NativeAccount.h"

#include <nlohmann/json.hpp>

#include <array>

namespace ayotbi::desktop {
namespace {

using namespace workspaceColours;

juce::String tr(const char* text) { return juce::String::fromUTF8(text); }

constexpr int maxVisibleLanes = 8;
constexpr int rowHeight = 22;

juce::String commitDraftError(std::string_view code)
{
    if (code == "no_session" || code == "session_rejected")
        return tr("AI를 사용하려면 도구 → 협업 계정에서 로그인해주세요.");
    if (code == "assistant_unconfigured" || code == "assistant_unavailable")
        return tr("현재 협업 서버에서 커밋 메시지 생성을 사용할 수 없습니다.");
    if (code == "assistant_daily_limit")
        return tr("오늘 사용할 수 있는 Qwen 요청을 모두 사용했습니다.");
    if (code == "credential_store_unavailable")
        return tr("운영체제 자격 증명 저장소에 접근하지 못했습니다.");

    return tr("커밋 메시지를 생성하지 못했습니다. 잠시 후 다시 시도해주세요.");
}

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

juce::Colour letterColour(char letter)
{
    return letter == 'A' ? gitAdded : letter == 'D' ? gitDeleted : letter == '!' ? gitConflict : gitModified;
}

Icon kindIcon(project::MusicObjectKind kind)
{
    using Kind = project::MusicObjectKind;
    switch (kind) {
        case Kind::track: case Kind::trackFolder: case Kind::route: return Icon::mixer;
        case Kind::audioClip: case Kind::midiClip: case Kind::pattern: case Kind::audioAsset: case Kind::takeGroup: return Icon::clip;
        case Kind::plugin: return Icon::device;
        case Kind::automationLane: return Icon::automation;
        case Kind::project: case Kind::tempoPoint: case Kind::timeSignature: case Kind::timelineMarker:
        case Kind::note: case Kind::automationPoint: case Kind::midiControl: return Icon::openFile;
    }
    return Icon::openFile;
}

}

class SourceControlPanel::MessageEditor final : public juce::TextEditor {
public:
    std::function<void()> onCommit;

    MessageEditor()
    {
        setMultiLine(true, true);
        setReturnKeyStartsNewLine(true);
        setScrollbarsShown(true);
        setFont(juce::Font(bodyFont()));
        setIndents(6, 5);
        setTitle(juce::String::fromUTF8("커밋 메시지"));
    }

    bool keyPressed(const juce::KeyPress& key) override
    {
        if (key.getKeyCode() == juce::KeyPress::returnKey && key.getModifiers().isCommandDown()) {
            if (onCommit) onCommit();
            return true;
        }
        return TextEditor::keyPressed(key);
    }

    [[nodiscard]] int desiredHeight() const
    {
        const auto lines = juce::jlimit(1, 6, getText().isEmpty() ? 1 : static_cast<int>(getTextHeight() / juce::jmax(1.0f, getFont().getHeight())));
        return 12 + static_cast<int>(std::ceil(getFont().getHeight() * 1.2f)) * lines;
    }
};

// A collapsible section header with a title, a count badge and trailing action buttons, as in VS Code views.
class SourceControlPanel::Section final : public juce::Component {
public:
    explicit Section(const juce::String& name) : name_(name)
    {
        setTitle(name);
        setWantsKeyboardFocus(true);
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    std::function<void()> onToggle;
    [[nodiscard]] bool expanded() const { return expanded_; }
    void setCount(int count) { if (count_ != count) { count_ = count; repaint(); } }
    void addAction(juce::Component& action) { actions_.push_back(&action); addAndMakeVisible(action); }

    void paint(juce::Graphics& g) override
    {
        auto area = getLocalBounds();
        if (hasKeyboardFocus(false)) {
            g.setColour(focusRing);
            g.drawRect(area, 1);
        }
        drawIcon(g, expanded_ ? Icon::chevronDown : Icon::chevronRight, area.removeFromLeft(20).toFloat().withSizeKeepingCentre(12.0f, 12.0f), secondary);
        g.setColour(workspaceColours::text);
        g.setFont(strongFont(captionSize));
        const auto titleWidth = juce::GlyphArrangement::getStringWidthInt(juce::Font(strongFont(captionSize)), name_);
        g.drawText(name_, area.removeFromLeft(titleWidth + 4), juce::Justification::centredLeft, false);
        if (count_ <= 0) return;
        const auto label = juce::String(count_);
        const auto width = juce::jmax(18, 8 + juce::GlyphArrangement::getStringWidthInt(juce::Font(captionFont()), label));
        const auto badge = area.removeFromLeft(width + 6).withSizeKeepingCentre(width, 16).toFloat();
        g.setColour(hoverFill);
        g.fillRoundedRectangle(badge, 8.0f);
        g.setColour(workspaceColours::text);
        g.setFont(captionFont());
        g.drawText(label, badge, juce::Justification::centred);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(2, 1);
        for (auto it = actions_.rbegin(); it != actions_.rend(); ++it) {
            if (!(*it)->isVisible()) continue;
            (*it)->setBounds(area.removeFromRight(22));
            area.removeFromRight(1);
        }
    }

    void mouseUp(const juce::MouseEvent& event) override
    {
        if (event.mouseWasClicked() && !event.mods.isPopupMenu()) toggle();
    }

    bool keyPressed(const juce::KeyPress& key) override
    {
        if (key != juce::KeyPress::returnKey && key != juce::KeyPress::spaceKey) return false;
        toggle();
        return true;
    }

private:
    void toggle()
    {
        expanded_ = !expanded_;
        repaint();
        if (onToggle) onToggle();
    }

    juce::String name_;
    bool expanded_ = true;
    int count_ = 0;
    std::vector<juce::Component*> actions_;
};

// Rows of changed objects. Hovering a row shows its inline actions.
class SourceControlPanel::ChangeList final : public juce::Component, private juce::ListBoxModel {
public:
    explicit ChangeList(SourceControlPanel& owner) : owner_(owner)
    {
        list_.setModel(this);
        list_.setRowHeight(rowHeight);
        list_.setColour(juce::ListBox::backgroundColourId, sidebar);
        list_.setTitle(tr("변경 사항"));
        addAndMakeVisible(list_);
    }

    ~ChangeList() override { list_.setModel(nullptr); }
    void update() { list_.updateContent(); list_.repaint(); }
    void resized() override { list_.setBounds(getLocalBounds()); }
    [[nodiscard]] int contentHeight() const { return static_cast<int>(owner_.rows_.size()) * rowHeight; }

private:
    class Row final : public juce::Component, public juce::SettableTooltipClient {
    public:
        explicit Row(ChangeList& owner) : owner_(owner)
        {
            for (auto* button : { &compare_, &discard_, &reveal_ }) addChildComponent(button);
            compare_.onClick = [this] { if (owner_.owner_.onCompare) owner_.owner_.onCompare(row().object); };
            discard_.onClick = [this] { owner_.owner_.controller_.discardWorkingChange(row().object); };
            reveal_.onClick = [this] { if (owner_.owner_.onReveal) owner_.owner_.onReveal(row().object); };
            setRepaintsOnMouseActivity(true);
        }

        void update(int index, bool selected)
        {
            index_ = index;
            selected_ = selected;
            if (index_ >= 0 && index_ < static_cast<int>(owner_.owner_.rows_.size())) setTooltip(row().detail);
            repaint();
        }

        void paint(juce::Graphics& g) override
        {
            if (index_ < 0 || index_ >= static_cast<int>(owner_.owner_.rows_.size())) return;
            const auto& change = row();
            const bool hover = isMouseOver(true);
            if (selected_) g.fillAll(selectionFill);
            else if (hover) g.fillAll(hoverFill.withAlpha(0.5f));
            auto area = getLocalBounds().withTrimmedLeft(20);
            drawIcon(g, kindIcon(change.object.kind), area.removeFromLeft(18).toFloat().withSizeKeepingCentre(14.0f, 14.0f), secondary);
            area.removeFromLeft(4);
            const auto colour = letterColour(change.letter);
            g.setColour(colour);
            g.setFont(strongFont(bodySize));
            g.drawText(juce::String::charToString(static_cast<juce::juce_wchar>(change.letter)), area.removeFromRight(18), juce::Justification::centred);
            if (hover) area.removeFromRight(70);
            const auto labelColour = change.letter == 'D' ? gitDeleted : change.letter == 'A' ? gitAdded : gitModified;
            g.setColour(labelColour);
            g.setFont(bodyFont());
            const auto labelWidth = juce::jmin(area.getWidth(), juce::GlyphArrangement::getStringWidthInt(juce::Font(bodyFont()), change.label) + 6);
            g.drawText(change.label, area.removeFromLeft(labelWidth), juce::Justification::centredLeft, true);
            g.setColour(disabled);
            g.setFont(captionFont());
            g.drawText(change.description, area, juce::Justification::centredLeft, true);
        }

        void resized() override
        {
            auto area = getLocalBounds().withTrimmedRight(20);
            reveal_.setBounds(area.removeFromRight(22).reduced(0, 1));
            discard_.setBounds(area.removeFromRight(22).reduced(0, 1));
            compare_.setBounds(area.removeFromRight(22).reduced(0, 1));
        }

        void mouseEnter(const juce::MouseEvent&) override { showActions(true); }
        void mouseExit(const juce::MouseEvent&) override { showActions(isMouseOver(true)); }

        void mouseUp(const juce::MouseEvent& event) override
        {
            owner_.list_.selectRow(index_);
            if (event.mods.isPopupMenu()) {
                juce::PopupMenu menu;
                menu.addItem(tr("변경 비교"), [this] { if (owner_.owner_.onCompare) owner_.owner_.onCompare(row().object); });
                menu.addItem(tr("편곡에서 보기"), [this] { if (owner_.owner_.onReveal) owner_.owner_.onReveal(row().object); });
                menu.addSeparator();
                menu.addItem(tr("변경 취소"), owner_.owner_.ready(), false, [this] { owner_.owner_.controller_.discardWorkingChange(row().object); });
                menu.showMenuAsync({});
                return;
            }
            if (owner_.owner_.onCompare) owner_.owner_.onCompare(row().object);
        }

    private:
        [[nodiscard]] const ChangeRow& row() const { return owner_.owner_.rows_[static_cast<std::size_t>(index_)]; }
        void showActions(bool visible)
        {
            compare_.setVisible(visible);
            discard_.setVisible(visible);
            discard_.setEnabled(owner_.owner_.ready());
            reveal_.setVisible(visible);
            repaint();
        }

        ChangeList& owner_;
        IconButton compare_ { Icon::openFile, juce::String::fromUTF8("변경 비교") };
        IconButton discard_ { Icon::discard, juce::String::fromUTF8("변경 취소 · HEAD로 되돌립니다 (실행 취소 가능)") };
        IconButton reveal_ { Icon::target, juce::String::fromUTF8("편곡에서 보기") };
        int index_ = -1;
        bool selected_ = false;
    };

    int getNumRows() override { return static_cast<int>(owner_.rows_.size()); }
    void paintListBoxItem(int, juce::Graphics&, int, int, bool) override {}

    juce::Component* refreshComponentForRow(int index, bool selected, juce::Component* existing) override
    {
        auto* row = dynamic_cast<Row*>(existing);
        if (index < 0 || index >= getNumRows()) { delete existing; return nullptr; }
        if (row == nullptr) { delete existing; row = new Row(*this); }
        row->update(index, selected);
        return row;
    }

    void returnKeyPressed(int index) override
    {
        if (index >= 0 && index < getNumRows() && owner_.onCompare) owner_.onCompare(owner_.rows_[static_cast<std::size_t>(index)].object);
    }

    SourceControlPanel& owner_;
    juce::ListBox list_;
};

// The commit graph: lanes, branch and remote badges, a hover card per commit, and a context menu.
class SourceControlPanel::Graph final : public juce::Component, private juce::ListBoxModel {
public:
    explicit Graph(SourceControlPanel& owner) : owner_(owner), list_(tr("Git 커밋 그래프"), this)
    {
        list_.setRowHeight(rowHeight + 2);
        list_.setColour(juce::ListBox::backgroundColourId, sidebar);
        list_.setTitle(tr("Git 커밋 그래프"));
        more_.onClick = [this] { owner_.controller_.loadMoreVersions(); };
        addAndMakeVisible(list_);
        addChildComponent(more_);
    }

    ~Graph() override { list_.setModel(nullptr); }

    void resized() override
    {
        auto area = getLocalBounds();
        if (more_.isVisible()) more_.setBounds(area.removeFromBottom(controlHeight));
        list_.setBounds(area);
    }

    [[nodiscard]] const std::vector<version::GraphReference>& references() const { return references_; }
    [[nodiscard]] const std::vector<version::GraphEntry>& commits() const { return commits_; }

    void reveal(const std::string& commit)
    {
        const auto found = std::find_if(commits_.begin(), commits_.end(), [&](const auto& entry) { return entry.commit == commit; });
        if (found == commits_.end()) return;
        const auto row = static_cast<int>(found - commits_.begin());
        list_.selectRow(row);
        list_.scrollToEnsureRowIsOnscreen(row);
    }

    void update()
    {
        const auto& page = owner_.controller_.versionGraph();
        more_.setEnabled(owner_.ready() && page.hasMore);
        if (more_.isVisible() != page.hasMore) {
            more_.setVisible(page.hasMore);
            resized();
        }
        references_ = page.references;
        const auto& repository = owner_.controller_.versionRepository();
        const auto head = repository && repository->head ? *repository->head : std::string {};
        if (commits_ == page.entries && head == head_) return;
        head_ = head;
        const int selected = list_.getSelectedRow();
        const auto commit = selected >= 0 && selected < getNumRows() ? commits_[static_cast<std::size_t>(selected)].commit : std::string {};
        commits_ = page.entries;
        layoutLanes();
        list_.updateContent();
        const auto found = std::find_if(commits_.begin(), commits_.end(), [&](const auto& entry) { return entry.commit == commit; });
        if (found == commits_.end()) list_.deselectAllRows();
        else list_.selectRow(static_cast<int>(found - commits_.begin()));
        list_.repaint();
    }

private:
    struct Link { int begin, end, colour; };
    struct Lanes {
        int lane = 0, colour = 0, width = 1;
        std::vector<Link> incoming, outgoing;
    };
    struct Badge { juce::String text; bool remote = false, head = false; };

    static std::vector<Badge> badges(const std::string& references)
    {
        std::vector<Badge> result;
        for (auto part : juce::StringArray::fromTokens(juce::String::fromUTF8(references.c_str()), ",", {})) {
            part = part.trim();
            if (part.isEmpty() || part == "HEAD") continue;
            Badge badge;
            badge.head = part.startsWith("HEAD -> ");
            if (badge.head) part = part.fromFirstOccurrenceOf("HEAD -> ", false, false);
            if (part.startsWith("tag: ")) part = part.substring(5);
            badge.remote = part.startsWith("ayotbi/");
            badge.text = refLabel(part.toStdString());
            result.push_back(badge);
        }
        return result;
    }

    void layoutLanes()
    {
        struct Lane { std::string target; int colour; };
        std::vector<Lane> active;
        int nextColour = 0;
        lanes_.clear();
        lanes_.reserve(commits_.size());

        for (const auto& commit : commits_) {
            const auto found = std::find_if(active.begin(), active.end(), [&](const Lane& lane) { return lane.target == commit.commit; });
            const auto incoming = active;
            int index = static_cast<int>(std::distance(active.begin(), found));
            if (found == active.end()) active.push_back({ commit.commit, nextColour++ });
            const auto current = active[static_cast<std::size_t>(index)];
            active.erase(active.begin() + index);

            Lanes row;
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
            lanes_.push_back(std::move(row));
        }
    }

    int getNumRows() override { return static_cast<int>(commits_.size()); }

    juce::String getNameForRow(int index) override
    {
        if (index < 0 || index >= getNumRows()) return {};
        const auto& commit = commits_[static_cast<std::size_t>(index)];
        return juce::String::fromUTF8(commit.subject.c_str()) + " · " + juce::String(commit.commit.substr(0, 8)) + " · "
            + juce::String::fromUTF8(commit.author.c_str());
    }

    juce::String getTooltipForRow(int index) override
    {
        if (index < 0 || index >= getNumRows()) return {};
        const auto& commit = commits_[static_cast<std::size_t>(index)];
        juce::String card = juce::String::fromUTF8(commit.subject.c_str());
        if (!commit.body.empty()) card += "\n\n" + juce::String::fromUTF8(commit.body.c_str());
        card += "\n\n" + juce::String::fromUTF8(commit.author.c_str());
        if (!commit.email.empty()) card += " <" + juce::String::fromUTF8(commit.email.c_str()) + ">";
        if (!commit.timestamp.empty())
            card += " · " + juce::Time(static_cast<juce::int64>(std::stoll(commit.timestamp)) * 1000).formatted("%Y-%m-%d %H:%M");
        card += "\n" + juce::String(commit.commit);
        juce::StringArray names;
        for (const auto& badge : badges(commit.references)) names.add((badge.remote ? tr("원격 ") : tr("브랜치 ")) + badge.text);
        if (!names.isEmpty()) card += "\n" + names.joinIntoString(" · ");
        return card;
    }

    void paintListBoxItem(int index, juce::Graphics& g, int width, int height, bool selected) override
    {
        if (index < 0 || index >= getNumRows()) return;
        const auto& row = lanes_[static_cast<std::size_t>(index)];
        const auto& commit = commits_[static_cast<std::size_t>(index)];
        const bool head = commit.commit == head_;
        if (selected) g.fillAll(selectionFill);

        const auto x = [](int lane) { return 12.0f + 12.0f * static_cast<float>(std::min(lane, maxVisibleLanes - 1)); };
        const auto y = static_cast<float>(height) / 2.0f;
        const auto colour = [](int value) { return trackColour(static_cast<std::size_t>(value)); };
        const auto draw = [&](const Link& link, float start, float end) {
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
        if (head) {
            g.setColour(sidebar);
            g.fillEllipse(x(row.lane) - 5.0f, y - 5.0f, 10.0f, 10.0f);
            g.setColour(colour(row.colour));
            g.drawEllipse(x(row.lane) - 5.0f, y - 5.0f, 10.0f, 10.0f, 2.0f);
        } else {
            g.fillEllipse(x(row.lane) - 4.0f, y - 4.0f, 8.0f, 8.0f);
        }

        auto area = juce::Rectangle<int>(20 + 12 * std::min(row.width, maxVisibleLanes), 0, 0, height).withRight(width - 4);
        const auto badgeFont = juce::Font(captionFont());
        for (const auto& badge : badges(commit.references)) {
            const auto label = (badge.remote ? juce::String::fromUTF8("☁ ") : juce::String()) + badge.text;
            const auto badgeWidth = juce::jmin(110, juce::GlyphArrangement::getStringWidthInt(badgeFont, label) + 12);
            if (area.getWidth() < badgeWidth + 60) break;
            const auto bounds = area.removeFromRight(badgeWidth).withSizeKeepingCentre(badgeWidth, 16).toFloat();
            area.removeFromRight(3);
            g.setColour(badge.head ? accent.withAlpha(0.22f) : raised);
            g.fillRoundedRectangle(bounds, 8.0f);
            g.setColour(badge.head ? accent : badge.remote ? infoColour : secondary);
            g.setFont(badgeFont);
            g.drawText(label, bounds.reduced(6.0f, 0.0f), juce::Justification::centred, true);
        }
        g.setColour(workspaceColours::text);
        g.setFont(head ? strongFont(bodySize) : bodyFont());
        g.drawText(juce::String::fromUTF8(commit.subject.c_str()), area.reduced(0, 1), juce::Justification::centredLeft, true);
    }

    void listBoxItemClicked(int index, const juce::MouseEvent& event) override
    {
        if (!event.mods.isPopupMenu() || index < 0 || index >= getNumRows()) return;
        list_.selectRow(index);
        const auto commit = commits_[static_cast<std::size_t>(index)];
        const bool available = owner_.ready();
        juce::PopupMenu menu;
        menu.addItem(tr("부모와 비교"), available && !commit.parents.empty(), false, [this, index] { compare(index); });
        menu.addItem(tr("여기서 브랜치 만들기…"), available, false, [this, commit] {
            if (owner_.onBranchFrom) owner_.onBranchFrom(commit.commit, juce::String(commit.commit.substr(0, 8)));
        });
        menu.addSeparator();
        menu.addItem(tr("커밋 SHA 복사"), [commit] { juce::SystemClipboard::copyTextToClipboard(commit.commit); });
        menu.addItem(tr("커밋 메시지 복사"), [commit] {
            juce::SystemClipboard::copyTextToClipboard(juce::String::fromUTF8((commit.subject + (commit.body.empty() ? "" : "\n\n" + commit.body)).c_str()));
        });
        menu.showMenuAsync({});
    }

    void listBoxItemDoubleClicked(int index, const juce::MouseEvent&) override { compare(index); }
    void returnKeyPressed(int index) override { compare(index); }

    void compare(int index)
    {
        auto& controller = owner_.controller_;
        if (index < 0 || index >= getNumRows() || controller.busy() || controller.inputActive()) return;
        const auto& commit = commits_[static_cast<std::size_t>(index)];
        if (commit.parents.empty()) return;

        const auto compareParent = [safe = juce::Component::SafePointer(&owner_), head = commit.commit](const std::string& parent) {
            if (!safe || safe->controller_.busy()) return;

            safe->controller_.compareVersions(parent, head);
            if (safe->onShowComparison) safe->onShowComparison();
            else if (safe->onOpenPanel) safe->onOpenPanel(createVersionReviewPanel(safe->controller_, {}), tr("커밋 비교"));
        };

        if (commit.parents.size() == 1) {
            compareParent(commit.parents.front());
            return;
        }

        juce::PopupMenu menu;
        for (std::size_t parentIndex = 0; parentIndex < commit.parents.size(); ++parentIndex) {
            const auto parent = commit.parents[parentIndex];
            menu.addItem(tr("부모 ") + juce::String(parentIndex + 1) + " · " + juce::String(parent.substr(0, 12)),
                [compareParent, parent] { compareParent(parent); });
        }
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(list_));
    }

    SourceControlPanel& owner_;
    juce::ListBox list_;
    juce::TextButton more_ { juce::String::fromUTF8("이전 커밋 더 보기") };
    std::vector<version::GraphEntry> commits_;
    std::vector<version::GraphReference> references_;
    std::vector<Lanes> lanes_;
    std::string head_;
};

// Conflicts of a merge in progress, shown like VS Code's "Merge Changes" section.
class SourceControlPanel::MergeList final : public juce::Component, private juce::ListBoxModel {
public:
    explicit MergeList(SourceControlPanel& owner) : owner_(owner)
    {
        list_.setModel(this);
        list_.setRowHeight(rowHeight);
        list_.setColour(juce::ListBox::backgroundColourId, sidebar);
        list_.setTitle(tr("병합 변경 사항"));
        addAndMakeVisible(list_);
    }

    ~MergeList() override { list_.setModel(nullptr); }
    void resized() override { list_.setBounds(getLocalBounds()); }
    void update() { list_.updateContent(); list_.repaint(); }
    [[nodiscard]] int count() const
    {
        const auto& preview = owner_.controller_.mergePreview();
        return preview ? static_cast<int>(preview->result.conflicts.size()) : 0;
    }

private:
    int getNumRows() override { return count(); }

    void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override
    {
        const auto& conflicts = owner_.controller_.mergePreview()->result.conflicts;
        if (row < 0 || row >= static_cast<int>(conflicts.size())) return;
        const auto& conflict = conflicts[static_cast<std::size_t>(row)];
        if (selected) g.fillAll(selectionFill);
        auto area = juce::Rectangle<int>(width, height).withTrimmedLeft(20).withTrimmedRight(20);
        g.setColour(gitConflict);
        g.setFont(strongFont(bodySize));
        g.drawText("!", area.removeFromRight(18), juce::Justification::centred);
        g.setFont(bodyFont());
        const auto label = conflict.path.empty() ? tr("문서 전체") : juce::String::fromUTF8(conflict.path.c_str());
        g.drawText(label, area, juce::Justification::centredLeft, true);
    }

    juce::String getTooltipForRow(int row) override
    {
        const auto& conflicts = owner_.controller_.mergePreview()->result.conflicts;
        if (row < 0 || row >= static_cast<int>(conflicts.size())) return {};
        return juce::String::fromUTF8(conflicts[static_cast<std::size_t>(row)].reason.c_str()) + tr(" · 클릭해 해결할 쪽을 고릅니다.");
    }

    void listBoxItemClicked(int, const juce::MouseEvent&) override
    {
        if (owner_.onOpenPanel)
            owner_.onOpenPanel(createVersionReviewPanel(owner_.controller_, owner_.controller_.versionAuthor().value_or(version::Author {})), tr("병합"));
    }

    SourceControlPanel& owner_;
    juce::ListBox list_;
};

SourceControlPanel::SourceControlPanel(DesktopController& controller)
    : controller_(controller), message_(std::make_unique<MessageEditor>()),
      changesHeader_(std::make_unique<Section>(juce::String::fromUTF8("변경 사항"))),
      graphHeader_(std::make_unique<Section>(juce::String::fromUTF8("그래프"))),
      mergeHeader_(std::make_unique<Section>(juce::String::fromUTF8("병합 변경 사항"))),
      merge_(std::make_unique<MergeList>(*this)), changes_(std::make_unique<ChangeList>(*this)), graph_(std::make_unique<Graph>(*this))
{
    setTitle(tr("소스 제어"));
    title_.setText(tr("소스 제어"), juce::dontSendNotification);
    title_.setFont(strongFont(captionSize));
    title_.setColour(juce::Label::textColourId, secondary);
    for (auto* label : { &notice_, &status_ }) {
        label->setFont(bodyFont());
        label->setColour(juce::Label::textColourId, secondary);
        label->setJustificationType(juce::Justification::topLeft);
    }
    for (auto* component : std::initializer_list<juce::Component*> { &title_, &commitIcon_, &refresh_, &more_, message_.get(), &draftCommit_, &primary_,
             &dropdown_, changesHeader_.get(), graphHeader_.get(), changes_.get(), graph_.get(), &status_ })
        addAndMakeVisible(component);
    addChildComponent(notice_);
    addChildComponent(*mergeHeader_);
    addChildComponent(*merge_);
    mergeHeader_->onToggle = [this] { resized(); };

    primary_.setColour(juce::TextButton::buttonColourId, accent);
    primary_.setColour(juce::TextButton::textColourOffId, accentText);
    dropdown_.setColour(juce::TextButton::buttonColourId, accent);
    dropdown_.setColour(juce::TextButton::textColourOffId, accentText);
    dropdown_.setButtonText(juce::String::fromUTF8("▾"));
    dropdown_.setTooltip(tr("커밋 작업 더 보기"));
    primary_.onClick = [this] { runPrimary(); };
    dropdown_.onClick = [this] { showCommitMenu(); };
    commitIcon_.onClick = [this] { commit(); };
    draftCommit_.setComponentID("scm-draft-commit-message");
    draftCommit_.setTooltip(tr("AI로 커밋 메시지 작성 (변경 요약을 Qwen에 전송)"));
    draftCommit_.onClick = [this] { draftCommitMessage(); };
    refresh_.onClick = [this] { if (ready()) controller_.refreshVersions(); };
    more_.onClick = [this] { showMoreMenu(); };
    message_->onCommit = [this] { commit(); };
    message_->onTextChange = [this] {
        draftCommit_.setEnabled(canDraftCommitMessage());
        resized();
    };
    changesHeader_->onToggle = [this] { resized(); };
    graphHeader_->onToggle = [this] { resized(); };
    for (auto* action : { &graphFilter_, &graphFetch_, &graphPull_, &graphPush_, &graphRefresh_, &graphCurrent_ })
        graphHeader_->addAction(*action);
    changesHeader_->addAction(discardAll_);
    discardAll_.onClick = [this] {
        juce::AlertWindow::showAsync(juce::MessageBoxOptions {}.withIconType(juce::MessageBoxIconType::QuestionIcon)
            .withTitle(tr("모든 변경 취소")).withMessage(tr("변경 ") + juce::String(changeCount()) + tr("개를 HEAD 상태로 되돌립니다. 실행 취소로 다시 적용할 수 있습니다."))
            .withButton(tr("모두 되돌리기")).withButton(tr("취소")).withAssociatedComponent(this),
            [safe = juce::Component::SafePointer(this)](int result) { if (safe && result == 1) safe->controller_.discardWorkingChange(std::nullopt); });
    };
    graphFilter_.onClick = [this] { showGraphFilter(); };
    graphFetch_.onClick = [this] { if (onFetch) onFetch(); };
    graphPull_.onClick = [this] { if (onPull) onPull(); };
    graphPush_.onClick = [this] { if (onPush) onPush(); };
    graphRefresh_.onClick = [this] { if (ready()) controller_.refreshVersions(); };
    graphCurrent_.onClick = [this] {
        if (const auto& repository = controller_.versionRepository(); repository && repository->head) graph_->reveal(*repository->head);
    };
    startTimerHz(5);
    refreshState();
}

SourceControlPanel::~SourceControlPanel()
{
    stopTimer();
}

bool SourceControlPanel::ready() const
{
    return !controller_.busy() && !controller_.inputActive() && !controller_.editingLocked();
}

void SourceControlPanel::setMessage(const juce::String& message)
{
    message_->setText(message, true);
}

juce::String SourceControlPanel::message() const
{
    return message_->getText();
}

void SourceControlPanel::focusMessage()
{
    if (message_->isShowing()) message_->grabKeyboardFocus();
}

void SourceControlPanel::paint(juce::Graphics& g)
{
    g.fillAll(sidebar);
}

void SourceControlPanel::resized()
{
    auto area = getLocalBounds().reduced(8, 6);
    auto header = area.removeFromTop(26);
    more_.setBounds(header.removeFromRight(24).withSizeKeepingCentre(24, 24));
    refresh_.setBounds(header.removeFromRight(24).withSizeKeepingCentre(24, 24));
    commitIcon_.setBounds(header.removeFromRight(24).withSizeKeepingCentre(24, 24));
    title_.setBounds(header.withTrimmedLeft(4));
    area.removeFromTop(4);

    const auto& repository = controller_.versionRepository();
    const bool initialised = repository && repository->initialised;
    message_->setVisible(initialised);
    draftCommit_.setVisible(initialised);
    commitIcon_.setVisible(initialised);
    dropdown_.setVisible(initialised && primaryAction_ == Primary::commit);
    notice_.setVisible(!initialised);
    for (auto* component : std::initializer_list<juce::Component*> { changesHeader_.get(), graphHeader_.get(), changes_.get(), graph_.get() })
        component->setVisible(initialised);

    if (!initialised) {
        notice_.setBounds(area.removeFromTop(64).reduced(4, 0));
        primary_.setBounds(area.removeFromTop(controlHeight + 4));
        status_.setBounds(area.removeFromTop(64).reduced(4, 6));
        return;
    }

    auto messageArea = area.removeFromTop(message_->desiredHeight());
    draftCommit_.setBounds(messageArea.removeFromRight(26).removeFromTop(24));
    message_->setBounds(messageArea.withTrimmedRight(2));
    area.removeFromTop(6);
    auto buttons = area.removeFromTop(controlHeight + 2);
    if (dropdown_.isVisible()) {
        dropdown_.setBounds(buttons.removeFromRight(24));
        buttons.removeFromRight(1);
    }
    primary_.setBounds(buttons);
    area.removeFromTop(8);

    status_.setBounds(area.removeFromBottom(status_.getText().isEmpty() ? 0 : 40).reduced(4, 2));
    const bool merging = merge_->count() > 0;
    mergeHeader_->setVisible(merging);
    merge_->setVisible(merging && mergeHeader_->expanded());
    if (merging) {
        mergeHeader_->setBounds(area.removeFromTop(22));
        if (mergeHeader_->expanded()) merge_->setBounds(area.removeFromTop(juce::jmin(merge_->count(), 6) * rowHeight));
        area.removeFromTop(4);
    }
    changesHeader_->setBounds(area.removeFromTop(22));
    if (changesHeader_->expanded()) {
        const auto wanted = juce::jmax(rowHeight, changes_->contentHeight());
        const auto limit = graphHeader_->expanded() ? (area.getHeight() - 22) * 45 / 100 : area.getHeight() - 22;
        changes_->setBounds(area.removeFromTop(juce::jmin(wanted, juce::jmax(rowHeight * 2, limit))));
    }
    changes_->setVisible(changesHeader_->expanded());
    area.removeFromTop(4);
    graphHeader_->setBounds(area.removeFromTop(22));
    graph_->setVisible(graphHeader_->expanded());
    if (graphHeader_->expanded()) graph_->setBounds(area.withTrimmedTop(2));
}

void SourceControlPanel::timerCallback()
{
    refreshState();
}

void SourceControlPanel::refreshState()
{
    const auto& repository = controller_.versionRepository();
    const bool initialised = repository && repository->initialised;
    const bool available = ready();
    const auto branch = initialised ? juce::String::fromUTF8(repository->branch.c_str()) : juce::String("main");

    if (committing_ && repository && repository->head != commitFromHead_) {
        committing_ = false;
        message_->clear();
        const bool push = std::exchange(pushAfterCommit_, false), sync = std::exchange(syncAfterCommit_, false);
        if (sync && onSync) onSync();
        else if (push && onPush) onPush();
    }
    if (committing_ && !controller_.busy() && repository && repository->head == commitFromHead_ && !controller_.dirty()) {
        // The commit ended without moving HEAD (for example a validation error). Keep the message for another try.
        committing_ = pushAfterCommit_ = syncAfterCommit_ = false;
    }

    const bool merging = initialised && controller_.pullMergePending();
    const bool hasChanges = initialised && (merging || !rows_.empty() || controller_.dirty()
        || controller_.storedDocumentHash() != repository->committedSourceHash || !repository->head);
    const auto& counts = controller_.remoteCounts();
    auto action = Primary::commit;
    if (!initialised) action = Primary::initialise;
    else if (!hasChanges && repository->head && controller_.remoteLink() && !controller_.remoteTracksCurrentBranch()) action = Primary::publish;
    else if (!hasChanges && controller_.remoteTracksCurrentBranch() && counts && (counts->first > 0 || counts->second > 0)) action = Primary::sync;
    if (action != primaryAction_) {
        primaryAction_ = action;
        resized();
    }

    if (!initialised) {
        notice_.setText(tr("이 프로젝트에는 버전 저장소가 없습니다. 저장소를 초기화하면 저장한 시점을 커밋으로 기록하고 브랜치로 나눌 수 있습니다."),
            juce::dontSendNotification);
        primary_.setButtonText(controller_.storedDocumentHash() && !controller_.dirty() ? tr("저장소 초기화") : tr("저장하고 저장소 초기화"));
        primary_.setEnabled(available && !controller_.snapshot().project->tracks.empty());
    } else {
        message_->setTextToShowWhenEmpty(merging ? tr("병합 메시지 (⌘Enter로 '") + branch + tr("'에 병합 커밋)")
                                                 : tr("메시지 (⌘Enter로 '") + branch + tr("'에 커밋)"), disabled);
        const bool transferring = controller_.remoteTransferring();
        if (action == Primary::sync) {
            primary_.setButtonText(tr("변경 사항 동기화  ") + juce::String(counts->first) + juce::String::fromUTF8("↓ ")
                + juce::String(counts->second) + juce::String::fromUTF8("↑"));
            primary_.setEnabled(available && !transferring);
        } else if (action == Primary::publish) {
            primary_.setButtonText(juce::String::fromUTF8("☁  ") + tr("브랜치 게시"));
            primary_.setEnabled(available && !transferring);
        } else {
            primary_.setButtonText(juce::String::fromUTF8("✓  ") + (merging ? tr("병합 커밋") : tr("커밋")));
            primary_.setEnabled(available && hasChanges && !committing_ && (!merging || controller_.mergePreview()->result.project));
        }
        commitIcon_.setEnabled(available && hasChanges && !committing_);
        dropdown_.setEnabled(commitIcon_.isEnabled());
    }
    draftCommit_.setEnabled(canDraftCommitMessage());
    refresh_.setEnabled(available);
    const bool linked = controller_.remoteLink().has_value();
    graphFetch_.setVisible(onFetch != nullptr);
    graphPull_.setVisible(onPull != nullptr);
    graphPush_.setVisible(onPush != nullptr);
    for (auto* button : { &graphFetch_, &graphPull_, &graphPush_ }) button->setEnabled(available && linked);
    graphRefresh_.setEnabled(available);
    discardAll_.setEnabled(available && !rows_.empty());
    discardAll_.setVisible(!rows_.empty());
    graphFilter_.setToggleState(!controller_.versionGraphReference().empty(), juce::dontSendNotification);

    if (localStatus_.isNotEmpty() && controller_.versionStatus() != localStatusBase_) localStatus_.clear();
    auto status = localStatus_.isNotEmpty() ? localStatus_ : controller_.versionStatus();
    if (commitDraftPending_) status = tr("AI가 커밋 메시지를 작성하고 있습니다…");
    if (status_.getText() != status) {
        const bool layout = status_.getText().isEmpty() != status.isEmpty();
        status_.setText(status, juce::dontSendNotification);
        if (layout) resized();
    }

    changesHeader_->setCount(static_cast<int>(rows_.size()));
    refreshRows();
    const auto conflicts = merge_->count();
    if (conflicts != shownConflicts_) {
        shownConflicts_ = conflicts;
        mergeHeader_->setCount(conflicts);
        merge_->update();
        resized();
    }
    if (isShowing()) graph_->update();
}

void SourceControlPanel::refreshRows()
{
    if (shownChanges_ == controller_.workingChangesRevision()) return;
    shownChanges_ = controller_.workingChangesRevision();
    rows_ = summariseChanges(controller_.workingChanges(), *controller_.snapshot().project);
    changesHeader_->setCount(static_cast<int>(rows_.size()));
    changes_->update();
    resized();
}

void SourceControlPanel::runPrimary()
{
    if (primaryAction_ == Primary::initialise) {
        if (!ready()) return;
        if (controller_.storedDocumentHash() && !controller_.dirty()) { controller_.initialiseVersions(); return; }
        controller_.requestSave([safe = juce::Component::SafePointer(this)](const storage::SavedProjectSnapshot&) {
            if (safe) safe->controller_.initialiseVersions();
        });
        return;
    }
    if (primaryAction_ == Primary::sync && onSync) { onSync(); return; }
    if (primaryAction_ == Primary::publish && onPublish) { onPublish(); return; }
    commit();
}

bool SourceControlPanel::canDraftCommitMessage() const
{
    const auto& repository = controller_.versionRepository();
    if (!repository || !repository->initialised || controller_.pullMergePending()
        || !ready() || committing_ || commitDraftPending_ || message_->getText().trim().isNotEmpty()) return false;

    if (!repository->head) return !controller_.snapshot().project->tracks.empty();

    return controller_.workingChangesCurrent() && !controller_.workingChanges().empty();
}

void SourceControlPanel::draftCommitMessage()
{
    if (!canDraftCommitMessage()) return;

    const auto source = controller_.snapshot();
    const auto& repository = *controller_.versionRepository();
    auto changes = summariseCommitChanges(controller_.workingChanges(), !repository.head);

    localStatus_.clear();
    commitDraftPending_ = true;
    refreshState();

    const auto safe = juce::Component::SafePointer(this);
    if (juce::Thread::launch([safe, changes = std::move(changes), generation = source.generation,
            revision = source.revision, branch = repository.branch, head = repository.head] {
        juce::String draft, error;
        try {
            draft = collaboration::draftCommitMessage(changes);
        } catch (const collaboration::AccountError& failure) {
            error = commitDraftError(failure.what());
        } catch (const std::exception&) {
            error = commitDraftError({});
        }

        juce::MessageManager::callAsync([safe, generation, revision, branch, head, draft, error] {
            if (!safe) return;

            safe->commitDraftPending_ = false;
            const auto current = safe->controller_.snapshot();
            const auto& currentRepository = safe->controller_.versionRepository();
            const bool sameContext = current.generation == generation && current.revision == revision
                && currentRepository && currentRepository->initialised && currentRepository->branch == branch && currentRepository->head == head
                && !safe->controller_.pullMergePending() && !safe->committing_;
            if (sameContext && safe->message().trim().isEmpty()) {
                if (error.isNotEmpty()) {
                    safe->showLocalStatus(error);
                    return;
                }
                safe->setMessage(draft);
            }
            safe->refreshState();
        });
    })) return;

    commitDraftPending_ = false;
    showLocalStatus(tr("커밋 메시지 생성을 시작하지 못했습니다."));
}

void SourceControlPanel::commit()
{
    const auto& repository = controller_.versionRepository();
    if (!repository || !repository->initialised || !ready() || committing_) return;

    if (controller_.pullMergePending()) {
        commitMerge();
        return;
    }

    const auto message = message_->getText().trim();
    if (message.isEmpty()) {
        showLocalStatus(tr("커밋 메시지를 입력해주세요."));
        focusMessage();
        return;
    }

    const auto body = message.toStdString();
    if (const auto& author = controller_.versionAuthor()) {
        commitWith(*author, body);
        return;
    }
    askForAuthor([safe = juce::Component::SafePointer(this), body](version::Author author) {
        if (!safe) return;
        safe->controller_.setVersionAuthor(author, [safe, author, body](bool saved) {
            if (safe && saved) safe->commitWith(author, body);
        });
    });
}

void SourceControlPanel::showLocalStatus(const juce::String& message)
{
    localStatus_ = message;
    localStatusBase_ = controller_.versionStatus();
    refreshState();
}

// Concludes a pull that stopped for conflicts or for a missing author, recording the merge on the current branch.
void SourceControlPanel::commitMerge()
{
    if (!controller_.mergePreview()->result.project) {
        showLocalStatus(tr("충돌을 모두 해결한 뒤 병합 커밋을 만들어주세요."));
        return;
    }
    auto message = message_->getText().trim();
    if (message.isEmpty()) message = tr("Merge remote branch '") + juce::String::fromUTF8(controller_.versionRepository()->branch.c_str()) + "'";
    const auto body = message.toStdString();
    const auto conclude = [safe = juce::Component::SafePointer(this), body](const version::Author& author) {
        if (!safe) return;
        safe->message_->clear();
        safe->controller_.commitPullMerge(author, body);
    };
    if (const auto& author = controller_.versionAuthor()) {
        conclude(*author);
        return;
    }
    askForAuthor([safe = juce::Component::SafePointer(this), conclude](version::Author author) {
        if (!safe) return;
        safe->controller_.setVersionAuthor(author, [author, conclude](bool saved) { if (saved) conclude(author); });
    });
}

void SourceControlPanel::commitWith(const version::Author& author, const std::string& message)
{
    const auto& repository = controller_.versionRepository();
    if (!repository) return;
    commitFromHead_ = repository->head;
    committing_ = true;
    controller_.saveAndCommitVersion(author, message);
}

void SourceControlPanel::askForAuthor(std::function<void(version::Author)> completion)
{
    authorDialog_ = std::make_unique<juce::AlertWindow>(tr("커밋 작성자"),
        tr("Git 설정에 이름과 이메일이 없습니다. 이 저장소의 커밋에 사용할 작성자를 한 번 입력해주세요."), juce::MessageBoxIconType::NoIcon, this);
    authorDialog_->addTextEditor("name", {}, tr("이름"));
    authorDialog_->addTextEditor("email", {}, tr("이메일"));
    authorDialog_->addButton(tr("저장하고 커밋"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    authorDialog_->addButton(tr("취소"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    authorDialog_->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe = juce::Component::SafePointer(this), done = std::move(completion)](int result) {
            if (!safe || !safe->authorDialog_) return;
            const auto name = safe->authorDialog_->getTextEditorContents("name").trim().toStdString();
            const auto email = safe->authorDialog_->getTextEditorContents("email").trim().toStdString();
            safe->authorDialog_.reset();
            if (result != 1) return;
            if (name.empty() || email.empty()) {
                safe->showLocalStatus(tr("작성자 이름과 이메일을 모두 입력해주세요."));
                return;
            }
            done({ name, email });
        }), false);
}

void SourceControlPanel::showGraphFilter()
{
    juce::PopupMenu menu;
    const auto& current = controller_.versionGraphReference();
    const bool available = ready();
    menu.addItem(tr("모든 브랜치"), available, current.empty(), [this] { controller_.selectVersionGraphReference({}); });
    juce::PopupMenu local, remote;
    for (const auto& reference : graph_->references()) {
        const auto name = juce::String::fromUTF8(reference.name.c_str());
        const bool isLocal = name.startsWith("refs/heads/");
        auto& target = isLocal ? local : remote;
        target.addItem(isLocal ? name.substring(11) : refLabel(name.substring(13).toStdString()), available, reference.name == current,
            [this, selected = reference.name] { controller_.selectVersionGraphReference(selected); });
    }
    menu.addSubMenu(tr("브랜치"), local, local.getNumItems() > 0);
    menu.addSubMenu(tr("원격 브랜치"), remote, remote.getNumItems() > 0);
    menu.addSeparator();
    menu.addItem(tr("커밋 검색…"), !graph_->commits().empty(), false, [this] {
        std::vector<QuickPickItem> items;
        for (const auto& commit : graph_->commits()) {
            const auto description = juce::String(commit.commit.substr(0, 8)) + " · " + juce::String::fromUTF8(commit.author.c_str());
            items.push_back({ juce::String::fromUTF8(commit.subject.c_str()), description, {},
                [this, sha = commit.commit] { graph_->reveal(sha); } });
        }
        auto* host = static_cast<juce::Component*>(findParentComponentOfClass<Workspace>());
        if (!host) host = getParentComponent();
        if (host) QuickPick::show(*host, tr("메시지·작성자·SHA로 커밋 검색"), std::move(items));
    });
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(graphFilter_));
}

void SourceControlPanel::showCommitMenu()
{
    juce::PopupMenu menu;
    const bool linked = controller_.remoteLink().has_value();
    menu.addItem(tr("커밋"), primary_.isEnabled(), false, [this] { commit(); });
    menu.addItem(tr("커밋 후 밀어넣기"), primary_.isEnabled() && linked && onPush != nullptr, false, [this] {
        commit();
        pushAfterCommit_ = committing_;
    });
    menu.addItem(tr("커밋 후 동기화"), primary_.isEnabled() && linked && onSync != nullptr, false, [this] {
        commit();
        syncAfterCommit_ = committing_;
    });
    if (!linked) {
        menu.addSeparator();
        menu.addItem(tr("밀어넣기·동기화는 원격 연결 후 사용할 수 있습니다."), false, false, [] {});
    }
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(dropdown_));
}

void SourceControlPanel::showMoreMenu()
{
    const auto& repository = controller_.versionRepository();
    const bool initialised = repository && repository->initialised;
    const bool hasHead = initialised && repository->head.has_value();
    const bool available = ready();
    juce::PopupMenu menu;
    const auto open = [this](auto create, const char* title) {
        return [this, create, title] { if (onOpenPanel) onOpenPanel(create(), tr(title)); };
    };

    menu.addItem(tr("커밋"), initialised && primary_.isEnabled(), false, [this] { commit(); });
    menu.addItem(tr("새로고침"), available, false, [this] { controller_.refreshVersions(); });
    menu.addSeparator();

    juce::PopupMenu branches;
    branches.addItem(tr("브랜치 전환…"), available && hasHead, false, [this, open] {
        if (onBranchPicker) onBranchPicker();
        else open([this] { return createBranchPanel(controller_); }, "브랜치")();
    });
    branches.addItem(tr("브랜치·작업 공간 관리"), available && hasHead, false, open([this] { return createBranchPanel(controller_); }, "브랜치"));
    branches.addItem(tr("비교·병합…"), available && hasHead, false,
        open([this] { return createVersionReviewPanel(controller_, controller_.versionAuthor().value_or(version::Author {})); }, "비교·병합"));
    menu.addSubMenu(tr("브랜치"), branches, initialised);

    juce::PopupMenu remote;
    remote.addItem(tr("동기화"), available && hasHead && onSync != nullptr, false, [this] { if (onSync) onSync(); });
    remote.addItem(tr("내려받기"), available && hasHead && onPull != nullptr, false, [this] { if (onPull) onPull(); });
    remote.addItem(tr("밀어넣기"), available && hasHead && onPush != nullptr, false, [this] { if (onPush) onPush(); });
    remote.addItem(tr("가져오기"), available && hasHead && onFetch != nullptr, false, [this] { if (onFetch) onFetch(); });
    if (controller_.pullMergePending())
        remote.addItem(tr("병합 중단"), available, false, [this] { controller_.abortPullMerge(); });
    remote.addItem(tr("원격 연결·전송…"), available && initialised, false, open([this] { return createRemoteSyncPanel(controller_); }, "원격"));
    remote.addItem(tr("협업 계정…"), true, false, open([] { return createCollaborationPanel(); }, "협업 계정"));
    menu.addSubMenu(tr("원격"), remote, initialised);

    juce::PopupMenu changes;
    changes.addItem(tr("모든 변경 취소…"), available && hasHead && !rows_.empty(), false, [this] { discardAll_.triggerClick(); });
    changes.addItem(tr("전체 변경 비교"), available && hasHead, false, [this] {
        controller_.compareWorkingVersion();
        if (onShowComparison) onShowComparison();
        else if (onOpenPanel) onOpenPanel(createVersionReviewPanel(controller_, {}), tr("변경 비교"));
    });
    menu.addSubMenu(tr("변경 사항"), changes, hasHead);
    menu.addSeparator();
    menu.addItem(tr("버전 저장소 정보"), initialised, false, open([this] { return createVersionPanel(controller_); }, "버전 저장소"));
    if (onShowOutput) menu.addItem(tr("Git 출력 보기"), true, false, [this] { onShowOutput(); });
    if (onCommandPalette) menu.addItem(tr("명령 팔레트…\t⇧⌘P"), true, false, [this] { onCommandPalette(); });
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(more_));
}

}
