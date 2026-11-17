#include "VersionReviewPanel.h"

#include <algorithm>
#include <limits>
#include "WorkspaceColours.h"

namespace ayotbi::desktop {
namespace {

juce::String tr(const char* text) { return juce::String::fromUTF8(text); }
juce::String utf8(std::string_view text) { return juce::String::fromUTF8(text.data(), static_cast<int>(text.size())); }

juce::String previewValue(const std::optional<std::string>& value)
{
    if (!value) return tr("없음");

    constexpr int visibleCharacters = 120;
    auto text = utf8(*value);
    if (text.length() > visibleCharacters) text = text.substring(0, visibleCharacters) + tr("…");
    return text;
}

juce::String objectName(project::MusicObjectKind kind)
{
    using Kind = project::MusicObjectKind;
    switch (kind) {
    case Kind::project: return tr("곡");
    case Kind::track: return tr("트랙");
    case Kind::audioAsset: return tr("음원");
    case Kind::audioClip: return tr("오디오 클립");
    case Kind::pattern: return tr("패턴");
    case Kind::note: return tr("노트");
    case Kind::midiControl: return tr("MIDI 표현");
    case Kind::timelineMarker: return tr("타임라인 마커");
    case Kind::takeGroup: return tr("테이크 그룹");
    case Kind::midiClip: return tr("미디 클립");
    case Kind::plugin: return tr("플러그인");
    case Kind::route: return tr("라우팅");
    case Kind::automationLane: return tr("오토메이션 레인");
    case Kind::automationPoint: return tr("오토메이션 포인트");
    case Kind::tempoPoint: return tr("템포");
    case Kind::timeSignature: return tr("박자");
    }
    return {};
}

juce::String showChanges(const std::vector<project::MusicChange>& changes)
{
    constexpr std::size_t visibleChanges = 150;
    juce::String result;
    for (std::size_t index = 0; index < std::min(changes.size(), visibleChanges); ++index) {
        const auto& change = changes[index];
        result += objectName(change.object.kind) + " " + utf8(change.object.id) + utf8(change.property) + ": "
            + previewValue(change.before.json) + " " + utf8(project::musicName(change.before.unit)) + tr(" → ")
            + previewValue(change.after.json) + " " + utf8(project::musicName(change.after.unit));
        if (change.opaquePluginState) result += tr(" · 전체 상태·식별자");
        result += "\n";
    }
    if (changes.empty()) result += tr("음악 속성 변경 없음\n");
    if (changes.size() > visibleChanges) result += tr("화면에 처음 ") + juce::String(visibleChanges) + tr("개 표시\n");
    return result;
}

juce::String showMerge(const version::MergePreview& preview)
{
    juce::String result = tr("공통 기준 ") + juce::String(preview.baseCommit.substr(0, 12))
        + " · " + utf8(preview.request.left.name) + " " + juce::String(preview.request.left.commit.substr(0, 12))
        + " / " + utf8(preview.request.right.name) + " " + juce::String(preview.request.right.commit.substr(0, 12)) + "\n\n";
    constexpr std::size_t visibleConflicts = 100;
    const auto& conflicts = preview.result.conflicts;
    for (std::size_t index = 0; index < std::min(conflicts.size(), visibleConflicts); ++index) {
        const auto& conflict = conflicts[index];
        result += (conflict.path.empty() ? tr("전체 · 무결성 문제: 문서 하나 전체를 선택") : utf8(conflict.path) + " · " + utf8(conflict.reason)) + "\n";
        result += tr("기준 ") + previewValue(conflict.baseJson) + tr(" / 현재 ") + previewValue(conflict.leftJson)
            + tr(" / 상대 ") + previewValue(conflict.rightJson) + "\n";
        for (const auto& related : conflict.related) result += tr("함께 선택: ") + utf8(related.path) + "\n";
        if (!conflict.requiredOrder.empty()) {
            result += tr("필수 순서 ID: ");
            for (const auto& id : conflict.requiredOrder) result += utf8(id) + " ";
            result += "\n";
        }
    }
    if (conflicts.size() > visibleConflicts) result += tr("첫 100개 충돌 표시 · 선택하면 다음 항목을 표시합니다.\n");
    for (const auto& issue : preview.result.issues) result += utf8(issue.path) + " · " + utf8(issue.message) + "\n";

    result += preview.result.project ? tr("\n현재 → 검증한 병합 후보\n") : tr("\n현재 → 상대 커밋 비교\n");
    return result + showChanges(preview.changes);
}

class VersionReviewPanel final : public juce::Component, private juce::Timer {
public:
    VersionReviewPanel(DesktopController& controller, version::Author author) : controller_(controller)
    {
        setSize(920, 690);
        for (auto* label : { &title_, &intro_, &branch_, &status_ }) {
            addAndMakeVisible(label);
            label->setColour(juce::Label::textColourId, workspaceColours::text);
        }
        title_.setText(tr("커밋 비교와 음악 병합"), juce::dontSendNotification);
        intro_.setText(tr("두 저장 버전을 비교하거나 현재 브랜치와 상대 브랜치를 병합합니다.\n결과는 새 브랜치에 기록합니다. 원래 브랜치와 미커밋 편집은 유지됩니다."), juce::dontSendNotification);

        field(before_, "비교 기준 커밋 전체 ID", 40);
        field(after_, "비교 대상 커밋 전체 ID", 40);
        field(source_, "상대 브랜치 이름", 200);
        field(conflict_, "충돌 경로 또는 전체", 1024);
        field(order_, "직접 정한 순서 · ID를 쉼표로 구분", 8192);
        field(result_, "새 결과 브랜치 이름", 200);
        field(author_, "병합 작성자 이름", 256);
        field(email_, "병합 작성자 이메일", 256);
        field(message_, "병합 커밋 메시지", 4096);
        author_.setText(utf8(author.name), false);
        email_.setText(utf8(author.email), false);

        const auto& history = controller_.versionHistory();
        if (!history.empty()) after_.setText(utf8(history.front().commit), false);
        if (history.size() > 1) before_.setText(utf8(history[1].commit), false);

        addAndMakeVisible(list_);
        list_.setTitle(tr("커밋·음악 변경·충돌 목록"));
        list_.setMultiLine(true);
        list_.setReadOnly(true);
        list_.setScrollbarsShown(true);
        for (auto* button : { &compare_, &preview_, &base_, &left_, &right_, &setOrder_, &record_, &historyBranch_, &open_ })
            addAndMakeVisible(button);

        compare_.onClick = [this] { controller_.compareVersions(input(before_), input(after_)); };
        preview_.onClick = [this] { conflict_.clear(); controller_.previewVersionMerge(input(source_)); };
        base_.onClick = [this] { choose(project::MergeSide::base); };
        left_.onClick = [this] { choose(project::MergeSide::left); };
        right_.onClick = [this] { choose(project::MergeSide::right); };
        setOrder_.onClick = [this] {
            juce::StringArray items;
            items.addTokens(order_.getText(), ",", "");
            items.trim();
            items.removeEmptyStrings();
            std::vector<project::Id> ids;
            for (const auto& item : items) ids.push_back(item.toStdString());
            controller_.resolveVersionMerge({ conflictPath(), std::move(ids) });
        };
        record_.onClick = [this] {
            // A pull merge lands on the current branch, like VS Code concluding a merge; other merges make a new branch.
            if (controller_.pullMergePending()) controller_.commitPullMerge({ input(author_), input(email_) }, input(message_));
            else controller_.commitVersionMerge(input(result_), { input(author_), input(email_) }, input(message_));
        };
        historyBranch_.onClick = [this] { controller_.branchFromVersion(input(result_), input(before_)); };
        open_.onClick = [this] {
            if (const auto& result = controller_.mergeCommit()) controller_.switchBranch(result->branch);
        };

        controller_.refreshBranches();
        startTimerHz(5);
        timerCallback();
    }

    void paint(juce::Graphics& graphics) override { graphics.fillAll(workspaceColours::surface); }

    void resized() override
    {
        title_.setBounds(20, 12, 880, 24);
        intro_.setBounds(20, 40, 880, 42);
        before_.setBounds(24, 90, 340, 30); after_.setBounds(378, 90, 340, 30); compare_.setBounds(732, 90, 164, 30);
        branch_.setBounds(20, 130, 410, 32);
        source_.setBounds(438, 130, 280, 30); preview_.setBounds(732, 130, 164, 30);
        list_.setBounds(24, 172, 872, 250);
        conflict_.setBounds(24, 436, 410, 30);
        base_.setBounds(448, 436, 140, 30); left_.setBounds(602, 436, 140, 30); right_.setBounds(756, 436, 140, 30);
        order_.setBounds(24, 474, 694, 30); setOrder_.setBounds(732, 474, 164, 30);
        result_.setBounds(24, 514, 310, 30); author_.setBounds(348, 514, 220, 30); email_.setBounds(582, 514, 314, 30);
        message_.setBounds(24, 554, 500, 30); record_.setBounds(538, 554, 170, 30); historyBranch_.setBounds(722, 554, 174, 30);
        open_.setBounds(24, 600, 170, 30); status_.setBounds(206, 596, 690, 70);
    }

private:
    void field(juce::TextEditor& editor, const char* label, int maxLength)
    {
        addAndMakeVisible(editor);
        editor.setTitle(tr(label));
        editor.setTextToShowWhenEmpty(tr(label), workspaceColours::disabled);
        editor.setInputRestrictions(maxLength);
    }

    static std::string input(const juce::TextEditor& editor) { return editor.getText().trim().toStdString(); }
    std::string conflictPath() const { const auto selected = input(conflict_); return selected == "전체" ? std::string {} : selected; }
    void choose(project::MergeSide side) { controller_.resolveVersionMerge({ conflictPath(), side }); }

    void refreshList()
    {
        if (const auto& comparison = controller_.versionComparison()) {
            list_.setText(utf8(comparison->beforeCommit) + tr(" → ") + utf8(comparison->afterCommit) + "\n\n" + showChanges(comparison->changes), false);
        } else if (const auto& preview = controller_.mergePreview()) {
            list_.setText(showMerge(*preview), false);
            if (const auto& conflicts = preview->result.conflicts; !conflicts.empty() && std::none_of(conflicts.begin(), conflicts.end(),
                    [&](const auto& conflict) { return conflict.path == conflictPath(); })) {
                conflict_.setText(conflicts.front().path.empty() ? tr("전체") : utf8(conflicts.front().path), false);
            } else if (conflict_.getText().isEmpty() && !conflicts.empty() && conflicts.front().path.empty()) {
                conflict_.setText(tr("전체"), false);
            }
        } else {
            juce::String entries = tr("현재 이력에서 전체 커밋 ID를 복사할 수 있습니다.\n\n");
            for (const auto& entry : controller_.versionHistory()) entries += utf8(entry.commit) + " · " + utf8(entry.message) + "\n";
            if (!controller_.branchList().empty()) entries += tr("\n브랜치\n");
            for (const auto& branch : controller_.branchList()) entries += utf8(branch.name) + " · " + juce::String(branch.head.substr(0, 12)) + "\n";
            list_.setText(entries, false);
        }
    }

    void timerCallback() override
    {
        const auto& repository = controller_.versionRepository();
        const auto& preview = controller_.mergePreview();
        const bool available = !controller_.busy() && !controller_.editingLocked() && !controller_.inputActive() && repository && repository->head;
        const auto selectedPath = conflictPath();
        const project::MergeConflict* selected = nullptr;
        if (available && preview) {
            const auto& conflicts = preview->result.conflicts;
            const auto found = std::find_if(conflicts.begin(), conflicts.end(), [&](const auto& conflict) { return conflict.path == selectedPath; });
            if (found != conflicts.end()) selected = &*found;
        }
        const bool pull = controller_.pullMergePending();
        const bool resultName = pull || result_.getText().trim().isNotEmpty();
        result_.setEnabled(!pull);
        record_.setButtonText(pull ? tr("현재 브랜치에 병합 커밋") : tr("병합 버전 기록"));
        if (pull && message_.isEmpty() && repository) message_.setText(tr("Merge remote branch '") + utf8(repository->branch) + "'", false);
        const bool stopped = available && !controller_.playing() && !controller_.hasPendingMidiBackup();
        compare_.setEnabled(available && before_.getText().length() == 40 && after_.getText().length() == 40);
        preview_.setEnabled(available && source_.getText().trim().isNotEmpty());
        base_.setEnabled(selected != nullptr); left_.setEnabled(selected != nullptr); right_.setEnabled(selected != nullptr);
        setOrder_.setEnabled(selected && selected->reason == "order_context");
        record_.setEnabled(stopped && preview && preview->result.project && resultName
            && author_.getText().trim().isNotEmpty() && email_.getText().trim().isNotEmpty() && message_.getText().trim().isNotEmpty());
        historyBranch_.setEnabled(stopped && resultName && before_.getText().length() == 40);
        open_.setEnabled(stopped && controller_.mergeCommit().has_value());
        branch_.setText(repository ? tr("현재 브랜치: ") + utf8(repository->branch) : tr("버전 저장소 확인 전"), juce::dontSendNotification);

        const auto revision = controller_.versionReviewRevision();
        const auto branchCount = controller_.branchList().size();
        const auto head = repository ? repository->head : std::nullopt;
        if (revision != shownRevision_ || branchCount != shownBranchCount_ || head != shownHead_) {
            shownRevision_ = revision;
            shownBranchCount_ = branchCount;
            shownHead_ = head;
            refreshList();
        }

        auto status = controller_.versionReviewStatus();
        if (status.isEmpty() || (controller_.status() == controller_.branchStatus() && status != controller_.status()))
            status += (status.isEmpty() ? juce::String {} : "\n") + controller_.branchStatus();
        status_.setText(status, juce::dontSendNotification);
    }

    DesktopController& controller_;
    juce::Label title_, intro_, branch_, status_;
    juce::TextEditor before_, after_, source_, conflict_, order_, result_, author_, email_, message_, list_;
    juce::TextButton compare_ { tr("커밋 비교") }, preview_ { tr("병합 미리보기") };
    juce::TextButton base_ { tr("기준 선택") }, left_ { tr("현재 선택") }, right_ { tr("상대 선택") }, setOrder_ { tr("입력한 순서 적용") };
    juce::TextButton record_ { tr("병합 버전 기록") }, historyBranch_ { tr("기준 커밋에서 분기") }, open_ { tr("병합 결과 브랜치 열기") };
    std::uint64_t shownRevision_ = std::numeric_limits<std::uint64_t>::max();
    std::size_t shownBranchCount_ = 0;
    std::optional<std::string> shownHead_;
};

class VersionReviewWindow final : public juce::DialogWindow {
public:
    VersionReviewWindow(DesktopController& controller, version::Author author)
        : DialogWindow(tr("커밋 비교·병합"), workspaceColours::surface, true)
    {
        setUsingNativeTitleBar(true);
        setContentOwned(new VersionReviewPanel(controller, std::move(author)), true);
        centreWithSize(920, 690);
        setVisible(true);
    }
    void closeButtonPressed() override { setVisible(false); }
};

}

std::unique_ptr<juce::Component> createVersionReviewPanel(DesktopController& controller, version::Author author)
{
    return std::make_unique<VersionReviewPanel>(controller, std::move(author));
}

std::unique_ptr<juce::DialogWindow> createVersionReviewWindow(DesktopController& controller, version::Author author)
{
    return std::make_unique<VersionReviewWindow>(controller, std::move(author));
}

}
