#include "CompareEditor.h"
#include "WorkspaceColours.h"

namespace ayotbi::desktop {
namespace {

using namespace workspaceColours;

juce::String tr(const char* text) { return juce::String::fromUTF8(text); }

juce::Colour letterColour(char letter)
{
    return letter == 'A' ? gitAdded : letter == 'D' ? gitDeleted : gitModified;
}

juce::String valueText(const project::MusicValue& value)
{
    if (!value.json) return tr("—");
    auto text = juce::String::fromUTF8(value.json->c_str());
    if (text.startsWithChar('"')) text = text.unquoted();
    if (text.length() > 120) text = text.substring(0, 119) + tr("…");
    const auto unit = juce::String::fromUTF8(std::string(project::musicName(value.unit)).c_str());
    if (unit.isNotEmpty() && unit != "sha256") text += " " + unit;
    return text;
}

}

class CompareEditor::Objects final : public juce::ListBoxModel {
public:
    explicit Objects(CompareEditor& owner) : owner_(owner) {}
    int getNumRows() override { return static_cast<int>(owner_.rows_.size()); }

    void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override
    {
        if (row < 0 || row >= getNumRows()) return;
        const auto& change = owner_.rows_[static_cast<std::size_t>(row)];
        if (selected) g.fillAll(selectionFill);
        auto area = juce::Rectangle<int>(width, height).reduced(10, 0);
        g.setColour(letterColour(change.letter));
        g.setFont(strongFont(bodySize));
        g.drawText(juce::String::charToString(static_cast<juce::juce_wchar>(change.letter)), area.removeFromRight(16), juce::Justification::centred);
        g.setFont(bodyFont());
        const auto labelWidth = juce::jmin(area.getWidth(), juce::GlyphArrangement::getStringWidthInt(juce::Font(bodyFont()), change.label) + 8);
        g.drawText(change.label, area.removeFromLeft(labelWidth), juce::Justification::centredLeft, true);
        g.setColour(disabled);
        g.setFont(captionFont());
        g.drawText(change.description, area, juce::Justification::centredLeft, true);
    }

    void selectedRowsChanged(int row) override { owner_.select(row); }

private:
    CompareEditor& owner_;
};

class CompareEditor::Properties final : public juce::ListBoxModel {
public:
    explicit Properties(CompareEditor& owner) : owner_(owner) {}

    int getNumRows() override
    {
        const auto index = owner_.selected_;
        return index >= 0 && index < static_cast<int>(owner_.rows_.size())
            ? static_cast<int>(owner_.rows_[static_cast<std::size_t>(index)].changes.size()) : 0;
    }

    void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override
    {
        if (row < 0 || row >= getNumRows()) return;
        const auto& object = owner_.rows_[static_cast<std::size_t>(owner_.selected_)];
        const auto& change = object.changes[static_cast<std::size_t>(row)];
        if (selected) g.fillAll(selectionFill);
        else if (row % 2 == 1) g.fillAll(raised.withAlpha(0.35f));

        const auto property = change.property.empty() ? juce::String() : juce::String::fromUTF8(change.property.c_str()).trimCharactersAtStart("/");
        auto subject = change.object == object.object ? (property.isEmpty() ? objectKindName(change.object.kind) : property)
                                                       : objectKindName(change.object.kind) + (property.isEmpty() ? juce::String() : " · " + property);
        if (change.kind == project::MusicChangeKind::added) subject += tr(" (추가)");
        else if (change.kind == project::MusicChangeKind::removed) subject += tr(" (삭제)");
        else if (change.kind == project::MusicChangeKind::orderChanged) subject += tr(" (순서)");

        auto area = juce::Rectangle<int>(width, height).reduced(10, 0);
        const auto column = (area.getWidth() - 200) / 2;
        g.setColour(workspaceColours::text);
        g.setFont(bodyFont());
        g.drawText(subject, area.removeFromLeft(200), juce::Justification::centredLeft, true);
        g.setColour(change.before.json ? gitDeleted.brighter(0.3f) : disabled);
        g.drawText(valueText(change.before), area.removeFromLeft(column).reduced(4, 0), juce::Justification::centredLeft, true);
        g.setColour(change.after.json ? gitAdded.brighter(0.2f) : disabled);
        g.drawText(valueText(change.after), area.reduced(4, 0), juce::Justification::centredLeft, true);
    }

    juce::String getTooltipForRow(int row) override
    {
        if (row < 0 || row >= getNumRows()) return {};
        const auto& change = owner_.rows_[static_cast<std::size_t>(owner_.selected_)].changes[static_cast<std::size_t>(row)];
        return tr("이전: ") + valueText(change.before) + "\n" + tr("이후: ") + valueText(change.after);
    }

private:
    CompareEditor& owner_;
};

CompareEditor::CompareEditor(DesktopController& controller)
    : controller_(controller), objects_(std::make_unique<Objects>(*this)), properties_(std::make_unique<Properties>(*this))
{
    setTitle(tr("변경 비교"));
    objectList_.setModel(objects_.get());
    propertyList_.setModel(properties_.get());
    for (auto* list : { &objectList_, &propertyList_ }) {
        list->setRowHeight(24);
        list->setColour(juce::ListBox::backgroundColourId, background);
        addAndMakeVisible(list);
    }
    objectList_.setTitle(tr("변경된 객체"));
    propertyList_.setTitle(tr("속성별 이전·이후 값"));
    heading_.setFont(strongFont(labelSize));
    status_.setFont(bodyFont());
    status_.setColour(juce::Label::textColourId, secondary);
    details_.setTooltip(tr("병합 미리보기·충돌 해결과 렌더 비교가 있는 패널을 디테일 영역에 엽니다."));
    details_.onClick = [this] { if (onDetails) onDetails(); };
    reveal_.onClick = [this] {
        if (onReveal && selected_ >= 0 && selected_ < static_cast<int>(rows_.size())) onReveal(rows_[static_cast<std::size_t>(selected_)].object);
    };
    for (auto* component : std::initializer_list<juce::Component*> { &heading_, &status_, &details_, &reveal_ }) addAndMakeVisible(component);
    startTimerHz(5);
    refresh();
}

CompareEditor::~CompareEditor()
{
    stopTimer();
    objectList_.setModel(nullptr);
    propertyList_.setModel(nullptr);
}

juce::String CompareEditor::title() const
{
    const auto& comparison = controller_.versionComparison();
    if (!comparison) return tr("변경 비교");
    const auto side = [](const std::string& commit) {
        return commit == "Working copy" ? juce::String::fromUTF8("작업본") : juce::String(commit.substr(0, 8));
    };
    return side(comparison->beforeCommit) + juce::String::fromUTF8(" ↔ ") + side(comparison->afterCommit);
}

void CompareEditor::focus(const std::optional<project::MusicObject>& object)
{
    wanted_ = object;
    shown_ = std::numeric_limits<std::uint64_t>::max();
    refresh();
}

void CompareEditor::timerCallback()
{
    if (shown_ != controller_.versionReviewRevision()) refresh();
}

void CompareEditor::refresh()
{
    shown_ = controller_.versionReviewRevision();
    const auto& comparison = controller_.versionComparison();
    rows_ = comparison ? summariseChanges(comparison->changes, *controller_.snapshot().project) : std::vector<ChangeRow> {};
    heading_.setText(title(), juce::dontSendNotification);
    status_.setText(comparison ? juce::String(static_cast<int>(rows_.size())) + tr("개 객체 · 속성 변경 ")
            + juce::String(static_cast<int>(comparison->changes.size())) + tr("개")
        : controller_.versionReviewStatus().isNotEmpty() ? controller_.versionReviewStatus() : tr("비교할 변경을 기다리는 중…"),
        juce::dontSendNotification);
    objectList_.updateContent();

    int row = rows_.empty() ? -1 : 0;
    if (wanted_)
        for (std::size_t index = 0; index < rows_.size(); ++index)
            if (rows_[index].object == *wanted_) row = static_cast<int>(index);
    if (row >= 0) {
        objectList_.selectRow(row);
        objectList_.scrollToEnsureRowIsOnscreen(row);
    }
    select(row);
    repaint();
}

void CompareEditor::select(int row)
{
    selected_ = row;
    reveal_.setEnabled(row >= 0);
    propertyList_.updateContent();
    propertyList_.repaint();
}

void CompareEditor::paint(juce::Graphics& g)
{
    g.fillAll(background);
    g.setColour(separator);
    g.fillRect(objectList_.getRight(), objectList_.getY(), 1, objectList_.getHeight());
    const auto header = propertyList_.getBounds().withHeight(22).translated(0, -22);
    g.setColour(surface);
    g.fillRect(header);
    g.setColour(secondary);
    g.setFont(strongFont(captionSize));
    auto area = header.reduced(10, 0);
    const auto column = (area.getWidth() - 200) / 2;
    g.drawText(tr("속성"), area.removeFromLeft(200), juce::Justification::centredLeft);
    g.drawText(tr("이전"), area.removeFromLeft(column).reduced(4, 0), juce::Justification::centredLeft);
    g.drawText(tr("이후"), area.reduced(4, 0), juce::Justification::centredLeft);
}

void CompareEditor::resized()
{
    auto area = getLocalBounds();
    auto header = area.removeFromTop(36).reduced(12, 6);
    details_.setBounds(header.removeFromRight(120));
    header.removeFromRight(6);
    reveal_.setBounds(header.removeFromRight(110));
    heading_.setBounds(header.removeFromLeft(220));
    status_.setBounds(header);
    objectList_.setBounds(area.removeFromLeft(juce::jlimit(220, 340, getWidth() / 3)));
    area.removeFromLeft(1);
    area.removeFromTop(22);
    propertyList_.setBounds(area);
}

}
