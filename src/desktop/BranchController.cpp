#include "DesktopController.h"

namespace ayotbi::desktop {
namespace {
std::filesystem::path path(const juce::File& file)
{
    const auto text = file.getFullPathName().toStdString(); return std::filesystem::path(std::u8string(text.begin(), text.end()));
}
juce::File file(const std::filesystem::path& path)
{
    const auto bytes = path.u8string(); return juce::File(juce::String::fromUTF8(reinterpret_cast<const char*>(bytes.data()), static_cast<int>(bytes.size())));
}
template <typename T> T value(storage::StoreResult<T> result)
{
    if (const auto* error = std::get_if<storage::StoreError>(&result)) throw *error;
    return std::get<T>(std::move(result));
}
struct Listing {
    std::optional<version::RepositoryStatus> repository;
    std::vector<version::BranchInfo> branches;
    std::vector<version::HistoryEntry> history;
    version::GraphPage graph;
    std::optional<version::BranchInfo> created;
    std::optional<storage::StoreError> error;
};
struct Preparation {
    std::optional<storage::SavedProjectSnapshot> sourceSaved;
    std::optional<version::WorkspaceCandidate> candidate;
    std::optional<storage::StoreError> error;
};
bool matches(const project::ProjectSnapshot& left, const project::ProjectSnapshot& right)
{ return left.generation == right.generation && left.revision == right.revision && left.project == right.project; }
}

void DesktopController::refreshBranches() { startBranchListing(); }
void DesktopController::createBranch(std::string name) { startBranchListing(std::move(name)); }
void DesktopController::branchFromVersion(std::string name, std::string commit)
{ startBranchListing(std::move(name), std::move(commit)); }

void DesktopController::createAndSwitchBranch(std::string name, std::optional<std::string> startCommit)
{
    switchAfterCreate_ = name;
    startBranchListing(std::move(name), std::move(startCommit));
    if (!busy()) switchAfterCreate_.reset();
}

void DesktopController::startBranchListing(std::optional<std::string> create, std::optional<std::string> startCommit)
{
    if (busy() || editingLocked() || inputActive() || recoveryWriting_) return;
    if (create && (!versionRepository_ || !versionRepository_->head)) { changed(juce::String::fromUTF8("먼저 저장 버전을 기록하고 브랜치 목록을 확인해주세요.")); return; }
    if (create && playing()) { changed(juce::String::fromUTF8("재생을 정지한 뒤 브랜치를 만들어주세요.")); return; }
    busy_ = true; versionWriting_ = create.has_value(); const auto source = snapshot(); const auto folder = folder_; const auto expected = versionRepository_;
    branchStatus_ = create ? juce::String::fromUTF8("선택한 Git 커밋에서 새 브랜치를 만듭니다…") : juce::String::fromUTF8("브랜치와 작업 공간을 확인합니다…"); changed(branchStatus_);
    io_.addJob([target = std::weak_ptr(completion_), source, folder, create, startCommit, expected] {
        Listing result;
        try {
            version::GitRepository repository(path(folder));
            if (create) result.created = value(repository.createBranch({ *create, expected->branch, *expected->head, startCommit }));
            result.repository = value(repository.status()); result.branches = value(repository.branches());
            if (result.repository->head) result.history = value(repository.history());
            if (result.repository->head) result.graph = value(repository.graphHistory());
        } catch (const storage::StoreError& error) { result.error = error; }
        catch (const std::exception& error) { result.error = storage::StoreError { "git_branches", error.what(), {} }; }
        post(target, [source, folder, result = std::move(result)](DesktopController& self) {
            self.busy_ = false; self.versionWriting_ = false;
            if (self.folder_ != folder || self.snapshot().generation != source.generation) return;
            if (result.repository) self.versionRepository_ = result.repository;
            self.branches_ = result.branches;
            self.versionHistory_ = result.history;
            self.versionGraph_ = std::move(result.graph);
            self.versionGraphReference_.clear();
            if (result.created) self.branchStatus_ = juce::String::fromUTF8("브랜치 생성 완료 · ") + juce::String::fromUTF8(result.created->name.c_str())
                + juce::String::fromUTF8(" · 열기로 작업 공간을 선택하세요.");
            else if (result.error) self.branchStatus_ = juce::String::fromUTF8(result.error->message.c_str());
            else self.branchStatus_ = juce::String::fromUTF8("브랜치 ") + juce::String(result.branches.size()) + juce::String::fromUTF8("개 조회 · 현재 편집은 전환 전에 저장하며 Git 커밋하지 않습니다.");
            if (result.created && result.error) self.branchStatus_ += "\n" + juce::String::fromUTF8(result.error->message.c_str());
            self.changed(self.branchStatus_);
            const auto switchTo = std::exchange(self.switchAfterCreate_, std::nullopt);
            if (switchTo && result.created && result.created->name == *switchTo && !result.error) self.switchBranch(*switchTo);
        });
    });
}

void DesktopController::switchBranch(std::string name)
{
    if (busy() || editingLocked() || inputActive() || recoveryWriting_ || !applyPluginParameterEdits()) return;
    if (playing() || hasPendingMidiBackup()) { changed(juce::String::fromUTF8("재생을 정지하고 보존 중인 MIDI 원본을 내보낸 뒤 전환해주세요.")); return; }
    if (!versionRepository_ || !versionRepository_->initialised || !versionRepository_->head) { changed(juce::String::fromUTF8("먼저 버전 저장소와 브랜치 목록을 확인해주세요.")); return; }
    if (versionRepository_->branch == name && documentHash_) { changed(juce::String::fromUTF8("이미 선택한 브랜치입니다. 현재 편집을 유지합니다.")); return; }
    const auto source = snapshot(); const auto folder = folder_; const auto store = store_; const auto expectedDocument = documentHash_;
    std::optional<std::string> expectedHead;
    for (const auto& branch : branches_) if (branch.name == name) expectedHead = branch.head;
    std::optional<storage::CapturedProjectSnapshot> captured;
    // A failed initial project load leaves only the untouched placeholder
    // editor. Its random ID must never replace the existing project's file.
    const bool unopened = !documentHash_ && pristine_ && source.project->tracks.empty() && folder.getChildFile("project.json").existsAsFile();
    if (!unopened) {
        juce::ScopedValueSetter<bool> preparing(preparingRuntime_, true);
        auto capture = storage::captureProjectSnapshot(session_->editor(), runtime().pluginSnapshots());
        if (const auto* error = std::get_if<storage::StoreError>(&capture)) { changed(juce::String::fromUTF8(error->message.c_str())); return; }
        captured = std::get<storage::CapturedProjectSnapshot>(std::move(capture));
    }
    busy_ = true; versionWriting_ = true;
    branchStatus_ = juce::String::fromUTF8("현재 편집을 보존하고 대상 문서·미디어를 준비합니다…"); changed(branchStatus_);
    io_.addJob([target = std::weak_ptr(completion_), source, folder, store, expectedDocument, name, expectedHead, captured = std::move(captured), lifetime = cancelled_] {
        Preparation result;
        try {
            if (captured) result.sourceSaved = value(storage::saveProjectSnapshot(*captured, source, *store, expectedDocument));
            version::GitRepository repository(path(folder)); const auto head = expectedHead ? *expectedHead : value(repository.branchHead(name));
            result.candidate = value(repository.prepareWorkspace(name, head, [lifetime] { return lifetime->load(); }));
        } catch (const storage::StoreError& error) { result.error = error; }
        catch (const std::exception& error) { result.error = storage::StoreError { "branch_prepare", error.what(), {} }; }
        post(target, [source, folder, result = std::move(result)](DesktopController& self) mutable {
            if (self.folder_ != folder || !matches(self.snapshot(), source)) {
                self.busy_ = false; self.versionWriting_ = false; self.changed(juce::String::fromUTF8("전환 요청 뒤 현재 편집이 달라 활성화를 거절했습니다.")); return;
            }
            if (result.sourceSaved) { self.saved_ = result.sourceSaved; self.documentHash_ = result.sourceSaved->documentHash; }
            if (result.error) {
                self.busy_ = false; self.versionWriting_ = false;
                self.branchStatus_ = juce::String::fromUTF8("현재 프로젝트 유지 · ") + juce::String::fromUTF8(result.error->message.c_str()); self.changed(self.branchStatus_); return;
            }
            juce::ScopedValueSetter<bool> preparing(self.preparingRuntime_, true);
            try {
                auto transition = std::make_unique<BranchTransition>(); transition->candidate = std::move(*result.candidate); transition->source = source;
                transition->store = std::make_shared<storage::ProjectStore>(transition->candidate.folder);
                transition->session = std::make_unique<session::ProjectSession>(transition->candidate.stored.project, juce::Uuid().toString().toStdString(),
                    [&self, store = transition->store](const project::ProjectSnapshot& candidate) { return self.prepareRuntime(candidate, *store); });
                self.branchTransition_ = std::move(transition);
                self.branchStatus_ = juce::String::fromUTF8("실행 후보 준비 완료 · 활성 위치를 검증합니다…"); self.changed(self.branchStatus_);
                const auto candidate = self.branchTransition_->candidate;
                self.io_.addJob([target = std::weak_ptr(self.completion_), folder, source, candidate, lifetime = self.cancelled_] {
                    const auto activated = version::GitRepository(path(folder)).activateWorkspace(candidate, [lifetime] { return lifetime->load(); });
                    post(target, [source, folder, activated](DesktopController& self) {
                        if (!self.branchTransition_ || self.folder_ != folder || !matches(self.snapshot(), source)) {
                            self.branchTransition_.reset(); self.busy_ = false; self.versionWriting_ = false;
                            self.changed(juce::String::fromUTF8("이전 전환의 결과를 현재 편집에 적용하지 않았습니다.")); return;
                        }
                        if (const auto* error = std::get_if<storage::StoreError>(&activated)) {
                            self.branchTransition_.reset(); self.busy_ = false; self.versionWriting_ = false;
                            self.branchStatus_ = juce::String::fromUTF8("현재 프로젝트 유지 · ") + juce::String::fromUTF8(error->message.c_str()); self.changed(self.branchStatus_); return;
                        }
                        auto transition = std::move(self.branchTransition_); self.stop(); self.session_ = std::move(transition->session); self.store_ = transition->store;
                        self.folder_ = file(transition->candidate.folder); self.documentHash_ = transition->candidate.stored.documentHash;
                        self.saved_ = storage::SavedProjectSnapshot { *self.documentHash_, self.snapshot() }; self.pristine_ = true;
                        self.versionRepository_.reset(); self.versionHistory_.clear(); self.versionGraph_ = {}; self.branches_.clear();
                        self.versionGraphReference_.clear();
                        self.clearVersionReview();
                        self.versionStatus_ = juce::String::fromUTF8("브랜치 작업 공간의 이력을 확인해주세요.");
                        self.recoveryIdentity_.reset(); self.recoveries_ = {}; self.recoveryFailed_ = false;
                        self.recoveryStatus_ = juce::String::fromUTF8("브랜치별 복구·원본을 분리해 보존합니다.");
                        self.busy_ = false; self.versionWriting_ = false;
                        self.branchStatus_ = juce::String::fromUTF8("브랜치 열기 완료 · ") + juce::String::fromUTF8(transition->candidate.branch.c_str())
                            + juce::String::fromUTF8(" · 이전 작업 보존 · Git 커밋은 별도");
                        self.changed(self.branchStatus_); self.refreshRecoveries(); self.refreshBranches();
                    });
                });
            } catch (const std::exception& error) {
                self.branchTransition_.reset(); self.busy_ = false; self.versionWriting_ = false;
                self.branchStatus_ = juce::String::fromUTF8("실행 후보 실패 · 현재 프로젝트 유지 · ") + juce::String::fromUTF8(error.what()); self.changed(self.branchStatus_);
            }
        });
    });
}

}
