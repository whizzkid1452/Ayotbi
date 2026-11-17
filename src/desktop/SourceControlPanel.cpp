#include "SourceControlPanel.h"

#include "BranchPanel.h"
#include "CollaborationPanel.h"
#include "GitHubReviews.h"
#include "RemoteSyncPanel.h"
#include "ReviewListPanel.h"
#include "VersionPanel.h"
#include "VersionReviewPanel.h"
#include "WorkspaceColours.h"

#include <array>

namespace ayotbi::desktop {
namespace {

using namespace workspaceColours;

juce::String tr(const char* text) { return juce::String::fromUTF8(text); }

constexpr int maxVisibleLanes = 8;
constexpr int rowHeight = 22;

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
        case Kind::track: case Kind::route: return Icon::mixer;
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
            for (auto* button : { &compare_, &reveal_ }) addChildComponent(button);
            compare_.onClick = [this] { if (owner_.owner_.onCompare) owner_.owner_.onCompare(row().object); };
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
            if (hover) area.removeFromRight(48);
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
            reveal_.setVisible(visible);
            repaint();
        }

        ChangeList& owner_;
        IconButton compare_ { Icon::openFile, juce::String::fromUTF8("변경 비교") };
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

// The commit graph: lanes, branch labels, a branch filter and message search.
class SourceControlPanel::Graph final : public juce::Component, private juce::ListBoxModel {
public:
    explicit Graph(SourceControlPanel& owner) : owner_(owner), list_(tr("Git 커밋 그래프"), this)
    {
        list_.setRowHeight(rowHeight + 2);
        list_.setColour(juce::ListBox::backgroundColourId, sidebar);
        list_.setTitle(tr("Git 커밋 그래프"));
        reference_.setTitle(tr("그래프 브랜치 필터"));
        reference_.onChange = [this] {
            const auto index = reference_.getSelectedId() - 2;
            if (index >= 0 && index < static_cast<int>(references_.size()))
                owner_.controller_.selectVersionGraphReference(references_[static_cast<std::size_t>(index)].name);
            else if (reference_.getSelectedId() == 1)
                owner_.controller_.selectVersionGraphReference({});
        };
        search_.setTitle(tr("불러온 커밋 검색"));
        search_.setTextToShowWhenEmpty(tr("메시지·작성자·SHA 검색"), disabled);
        search_.onTextChange = [this] { searchGraph(false); };
        search_.onReturnKey = [this] { searchGraph(true); };
        more_.onClick = [this] { owner_.controller_.loadMoreVersions(); };
        for (auto* component : std::initializer_list<juce::Component*> { &list_, &reference_, &search_, &more_ }) addAndMakeVisible(component);
    }

    ~Graph() override { list_.setModel(nullptr); }

    void resized() override
    {
        auto area = getLocalBounds();
        auto filters = area.removeFromTop(controlHeight);
        reference_.setBounds(filters.removeFromLeft(filters.getWidth() * 2 / 5));
        filters.removeFromLeft(4);
        search_.setBounds(filters);
        area.removeFromTop(4);
        if (more_.isVisible()) more_.setBounds(area.removeFromBottom(controlHeight));
        list_.setBounds(area);
    }

    void update()
    {
        const auto& page = owner_.controller_.versionGraph();
        const bool ready = owner_.ready();
        reference_.setEnabled(ready && !page.references.empty());
        more_.setEnabled(ready && page.hasMore);
        if (more_.isVisible() != page.hasMore) {
            more_.setVisible(page.hasMore);
            resized();
        }

        if (references_ != page.references || reference_.getNumItems() == 0) {
            references_ = page.references;
            reference_.clear(juce::dontSendNotification);
            reference_.addItem(tr("모든 브랜치"), 1);
            for (std::size_t index = 0; index < references_.size(); ++index) {
                const auto name = juce::String::fromUTF8(references_[index].name.c_str());
                reference_.addItem(name.startsWith("refs/heads/") ? name.substring(11) : refLabel(name.substring(13).toStdString()),
                    static_cast<int>(index) + 2);
            }
        }
        const auto& reference = owner_.controller_.versionGraphReference();
        const auto active = std::find_if(references_.begin(), references_.end(), [&](const auto& entry) { return entry.name == reference; });
        reference_.setSelectedId(active == references_.end() ? 1 : static_cast<int>(active - references_.begin()) + 2, juce::dontSendNotification);

        if (commits_ == page.entries) return;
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

    void searchGraph(bool next)
    {
        const auto query = search_.getText().trim();
        const int count = getNumRows();
        if (query.isEmpty() || count == 0) return;

        const int start = next ? list_.getSelectedRow() + 1 : 0;
        for (int offset = 0; offset < count; ++offset) {
            const int index = (start + offset) % count;
            const auto& commit = commits_[static_cast<std::size_t>(index)];
            if (!getNameForRow(index).containsIgnoreCase(query) && !juce::String(commit.commit).containsIgnoreCase(query)) continue;

            list_.selectRow(index);
            list_.scrollToEnsureRowIsOnscreen(index);
            return;
        }
        list_.deselectAllRows();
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
        return juce::String(commit.subject) + " · " + juce::String(commit.commit.substr(0, 8)) + " · " + juce::String(commit.author);
    }

    void paintListBoxItem(int index, juce::Graphics& g, int width, int height, bool selected) override
    {
        if (index < 0 || index >= getNumRows()) return;
        const auto& row = lanes_[static_cast<std::size_t>(index)];
        const auto& commit = commits_[static_cast<std::size_t>(index)];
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
        g.fillEllipse(x(row.lane) - 4.0f, y - 4.0f, 8.0f, 8.0f);
        const int textX = 20 + 12 * std::min(row.width, maxVisibleLanes);
        const auto ref = refLabel(commit.references);
        const int labelWidth = ref.isEmpty() ? 0 : std::min(96, std::max(0, width - textX - 86));
        g.setColour(workspaceColours::text);
        g.setFont(bodyFont());
        g.drawText(juce::String(commit.subject), textX, 1, std::max(0, width - textX - labelWidth - 4), height - 2,
            juce::Justification::centredLeft, true);
        if (labelWidth > 0) {
            g.setColour(raised);
            g.fillRoundedRectangle(static_cast<float>(width - labelWidth), y - 8.0f, static_cast<float>(labelWidth - 3), 16.0f, 3.0f);
            g.setColour(infoColour);
            g.setFont(captionFont());
            g.drawText(ref, width - labelWidth + 4, 0, labelWidth - 10, height, juce::Justification::centredLeft, true);
        }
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
            if (!safe || !safe->onOpenPanel || safe->controller_.busy()) return;

            safe->controller_.compareVersions(parent, head);
            safe->onOpenPanel(createVersionReviewPanel(safe->controller_, {}), tr("커밋 비교"));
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
    juce::ComboBox reference_;
    juce::TextEditor search_;
    juce::TextButton more_ { juce::String::fromUTF8("이전 커밋 더 보기") };
    std::vector<version::GraphEntry> commits_;
    std::vector<version::GraphReference> references_;
    std::vector<Lanes> lanes_;
};

SourceControlPanel::SourceControlPanel(DesktopController& controller)
    : controller_(controller), message_(std::make_unique<MessageEditor>()),
      changesHeader_(std::make_unique<Section>(juce::String::fromUTF8("변경 사항"))),
      graphHeader_(std::make_unique<Section>(juce::String::fromUTF8("그래프"))),
      changes_(std::make_unique<ChangeList>(*this)), graph_(std::make_unique<Graph>(*this))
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
    for (auto* component : std::initializer_list<juce::Component*> { &title_, &commitIcon_, &refresh_, &more_, message_.get(), &primary_,
             &dropdown_, changesHeader_.get(), graphHeader_.get(), changes_.get(), graph_.get(), &status_ })
        addAndMakeVisible(component);
    addChildComponent(notice_);

    primary_.setColour(juce::TextButton::buttonColourId, accent);
    primary_.setColour(juce::TextButton::textColourOffId, accentText);
    dropdown_.setColour(juce::TextButton::buttonColourId, accent);
    dropdown_.setColour(juce::TextButton::textColourOffId, accentText);
    dropdown_.setButtonText(juce::String::fromUTF8("▾"));
    dropdown_.setTooltip(tr("커밋 작업 더 보기"));
    primary_.onClick = [this] { runPrimary(); };
    dropdown_.onClick = [this] { showCommitMenu(); };
    commitIcon_.onClick = [this] { commit(); };
    refresh_.onClick = [this] { if (ready()) controller_.refreshVersions(); };
    more_.onClick = [this] { showMoreMenu(); };
    message_->onCommit = [this] { commit(); };
    message_->onTextChange = [this] { resized(); };
    changesHeader_->onToggle = [this] { resized(); };
    graphHeader_->onToggle = [this] { resized(); };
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

void SourceControlPanel::setMessage(const juce::String& text)
{
    message_->setText(text, true);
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

    message_->setBounds(area.removeFromTop(message_->desiredHeight()));
    area.removeFromTop(6);
    auto buttons = area.removeFromTop(controlHeight + 2);
    if (dropdown_.isVisible()) {
        dropdown_.setBounds(buttons.removeFromRight(24));
        buttons.removeFromRight(1);
    }
    primary_.setBounds(buttons);
    area.removeFromTop(8);

    status_.setBounds(area.removeFromBottom(status_.getText().isEmpty() ? 0 : 40).reduced(4, 2));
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

    auto action = Primary::commit;
    if (!initialised) action = Primary::initialise;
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
        message_->setTextToShowWhenEmpty(tr("메시지 (⌘Enter로 '") + branch + tr("'에 커밋)"), disabled);
        primary_.setButtonText(juce::String::fromUTF8("✓  ") + tr("커밋"));
        const bool changed = !rows_.empty() || controller_.dirty() || controller_.storedDocumentHash() != repository->committedSourceHash
            || !repository->head;
        primary_.setEnabled(available && changed && !committing_);
        commitIcon_.setEnabled(primary_.isEnabled());
        dropdown_.setEnabled(primary_.isEnabled());
    }
    refresh_.setEnabled(available);

    if (localStatus_.isNotEmpty() && controller_.versionStatus() != localStatusBase_) localStatus_.clear();
    const auto status = localStatus_.isNotEmpty() ? localStatus_ : controller_.versionStatus();
    if (status_.getText() != status) {
        const bool layout = status_.getText().isEmpty() != status.isEmpty();
        status_.setText(status, juce::dontSendNotification);
        if (layout) resized();
    }

    changesHeader_->setCount(static_cast<int>(rows_.size()));
    refreshRows();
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
        controller_.save([safe = juce::Component::SafePointer(this)](const storage::SavedProjectSnapshot&) {
            if (safe) safe->controller_.initialiseVersions();
        });
        return;
    }
    if (primaryAction_ == Primary::sync && onSync) { onSync(); return; }
    if (primaryAction_ == Primary::publish && onPublish) { onPublish(); return; }
    commit();
}

void SourceControlPanel::commit()
{
    const auto& repository = controller_.versionRepository();
    if (!repository || !repository->initialised || !ready() || committing_) return;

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
    remote.addItem(tr("원격 연결·전송…"), available && initialised, false, open([this] { return createRemoteSyncPanel(controller_); }, "원격"));
    remote.addItem(tr("협업 계정…"), true, false, open([] { return createCollaborationPanel(); }, "협업 계정"));
    menu.addSubMenu(tr("원격"), remote, initialised);

    juce::PopupMenu changes;
    changes.addItem(tr("전체 변경 비교"), available && hasHead, false, [this] {
        controller_.compareWorkingVersion();
        if (onOpenPanel) onOpenPanel(createVersionReviewPanel(controller_, {}), tr("변경 비교"));
    });
    menu.addSubMenu(tr("변경 사항"), changes, hasHead);
    menu.addSeparator();
    menu.addItem(tr("버전 저장소 정보"), initialised, false, open([this] { return createVersionPanel(controller_); }, "버전 저장소"));
    if (onShowOutput) menu.addItem(tr("Git 출력 보기"), true, false, [this] { onShowOutput(); });
    if (onCommandPalette) menu.addItem(tr("명령 팔레트…\t⇧⌘P"), true, false, [this] { onCommandPalette(); });
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(more_));
}

}
