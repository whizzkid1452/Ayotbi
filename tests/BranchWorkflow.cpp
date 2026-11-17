#include "BranchWorkflow.h"
#include "desktop/DesktopController.h"
#include "storage/FileIO.h"

namespace ayotbi::desktop::testing {
namespace {
void require(bool value, const std::string& message) { if (!value) throw std::runtime_error(message); }
template<class T> T success(storage::StoreResult<T> value)
{
    if (const auto* error = std::get_if<storage::StoreError>(&value)) throw std::runtime_error(error->code + ": " + error->message);
    return std::get<T>(std::move(value));
}
std::filesystem::path path(const juce::File& file)
{
    const auto value = file.getFullPathName().toStdString(); return std::filesystem::path(std::u8string(value.begin(), value.end()));
}
class Workflow final : public juce::Timer {
public:
    explicit Workflow(std::function<void(bool, juce::String)> completion) : completion_(std::move(completion))
    { controller_ = std::make_unique<DesktopController>(folder_); controller_->createDemo(); startTimerHz(50); }
    ~Workflow() override { stopTimer(); controller_.reset(); folder_.deleteRecursively(); }
private:
    void timerCallback() override
    {
        try {
            require(juce::Time::getMillisecondCounterHiRes() < deadline_, "Branch controller workflow timed out");
            if (controller_->busy() || controller_->recoveryWriting()) return;
            require(!controller_->audioDeviceOpen(), "Branch workflow opened an audio device");
            switch (stage_) {
            case 0:
                require(controller_->snapshot().project->tracks.size() == 2, "Branch demo failed"); controller_->save(); ++stage_; break;
            case 1:
                require(!controller_->dirty(), "Initial save failed"); controller_->initialiseVersions(); ++stage_; break;
            case 2:
                require(controller_->versionRepository() && controller_->versionRepository()->initialised, "Git initialisation failed");
                controller_->commitVersion({ "브랜치 검증", "test@example.invalid" }, "첫 버전"); ++stage_; break;
            case 3:
                require(controller_->versionRepository()->head.has_value(), "First commit failed");
                initial_ = *controller_->versionRepository()->head; controller_->createBranch("variation/한글"); ++stage_; break;
            case 4:
                require(controller_->branchList().size() == 2, "Branch creation/list failed: " + controller_->branchStatus().toStdString());
                require(controller_->editMasterGain(-3, controller_->snapshot()), "Unsaved main edit failed"); before_ = controller_->snapshot();
                controller_->switchBranch("variation/한글");
                require(controller_->editingLocked() && !controller_->execute(project::Undo {}), "Switch allowed editing"); ++stage_; break;
            case 5: {
                require(controller_->folder() != folder_ && controller_->snapshot().project->masterGainDb == 0
                    && controller_->snapshot().generation != before_.generation && !controller_->canUndo(), "Target did not start at committed source: " + controller_->branchStatus().toStdString());
                const auto main = success(storage::ProjectStore(path(folder_)).load());
                require(main.project.masterGainDb == -3 && success(version::GitRepository(path(folder_)).status()).head == initial_, "Main WIP lost or silently committed");
                featureFolder_ = controller_->folder(); require(controller_->editMasterGain(-6, controller_->snapshot()), "Linked edit failed"); controller_->save(); ++stage_; break;
            }
            case 6:
                require(!controller_->dirty() && success(storage::ProjectStore(path(featureFolder_)).load()).project.masterGainDb == -6, "Linked save used the old store");
                controller_->commitVersion({ "브랜치 검증", "test@example.invalid" }, "분기 버전"); ++stage_; break;
            case 7:
                require(controller_->versionHistory().front().parents == std::vector<std::string> { initial_ }, "Linked commit parent wrong");
                featureHead_ = controller_->versionHistory().front().commit; controller_->switchBranch("main"); ++stage_; break;
            case 8: {
                require(std::filesystem::equivalent(path(controller_->folder()), path(folder_))
                    && controller_->snapshot().project->masterGainDb == -3 && !controller_->canUndo(),
                    "Main WIP not restored: " + controller_->branchStatus().toStdString());
                require(success(storage::ProjectStore(path(featureFolder_)).load()).project.masterGainDb == -6
                    && success(version::GitRepository(path(featureFolder_)).status()).head == featureHead_, "Feature state was overwritten on return");
                version::GitRepository repository(path(folder_)); success(repository.createBranch({ "unsupported", "main", initial_ }));
                const auto candidate = success(repository.prepareWorkspace("unsupported", initial_)); storage::ProjectStore target(candidate.folder);
                auto invalidRuntime = candidate.stored.project;
                invalidRuntime.timeSignatures.push_back({ "off-bar-meter", { 960 }, 6, 8 });
                const auto saved = success(target.save({ std::make_shared<const project::Project>(invalidRuntime), "bad-runtime", 0 }, candidate.stored.documentHash));
                version::GitRepository targetRepository(candidate.folder);
                success(targetRepository.commitSaved({ saved.documentHash, "unsupported", "마디 중간의 박자표 후보", initial_, { "브랜치 검증", "test@example.invalid" } }));
                controller_->refreshBranches(); ++stage_; break;
            }
            case 9:
                require(controller_->editMasterGain(-4, controller_->snapshot()) && controller_->canUndo(), "Failure source edit failed"); before_ = controller_->snapshot();
                bookmark_ = storage::detail::readText(path(folder_) / ".local/active-workspace.json");
                controller_->switchBranch("unsupported"); ++stage_; break;
            case 10:
                require(std::filesystem::equivalent(path(controller_->folder()), path(folder_)) && controller_->snapshot().project == before_.project
                    && controller_->snapshot().generation == before_.generation && controller_->snapshot().revision == before_.revision
                    && controller_->canUndo() && storage::detail::readText(path(folder_) / ".local/active-workspace.json") == bookmark_,
                    "Failed engine candidate changed active model, Undo or bookmark");
                require(controller_->branchStatus().contains(juce::String::fromUTF8("실행 후보 실패")), "Unsupported candidate did not reach runtime rejection");
                require(controller_->execute(project::Undo {}) && controller_->snapshot().project->masterGainDb == -3, "Undo after failed switch unusable");
                controller_->switchBranch("variation/한글"); ++stage_; break;
            case 11:
                require(controller_->folder() == featureFolder_ && controller_->snapshot().project->masterGainDb == -6, "Return to feature WIP failed");
                controller_.reset(); controller_ = std::make_unique<DesktopController>(folder_); controller_->open(folder_); ++stage_; break;
            case 12:
                require(controller_->folder() == featureFolder_ && controller_->snapshot().project->masterGainDb == -6
                    && !controller_->dirty() && !controller_->canUndo(), "Restart did not resume active workspace");
                stopTimer(); completion_(true, "Native branches passed: uncommitted preservation, separate store/commit, return, failed engine candidate/Undo/bookmark and restart"); ++stage_; break;
            default: break;
            }
        } catch (const std::exception& error) { stopTimer(); completion_(false, juce::String::fromUTF8(error.what())); }
    }
    std::function<void(bool, juce::String)> completion_;
    juce::File folder_ = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("ayotbi-branch-ui-" + juce::Uuid().toString()), featureFolder_;
    std::unique_ptr<DesktopController> controller_; int stage_ = 0;
    double deadline_ = juce::Time::getMillisecondCounterHiRes() + 90000;
    std::string initial_, featureHead_, bookmark_; project::ProjectSnapshot before_;
};
}
std::unique_ptr<juce::Timer> startBranchWorkflow(std::function<void(bool, juce::String)> completion) { return std::make_unique<Workflow>(std::move(completion)); }
}
