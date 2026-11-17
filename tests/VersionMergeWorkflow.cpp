#include "VersionMergeWorkflow.h"
#include "desktop/DesktopController.h"

namespace ayotbi::desktop::testing {
namespace {

void require(bool condition, const std::string& message)
{
    if (!condition) throw std::runtime_error(message);
}

template<class T> T success(storage::StoreResult<T> value)
{
    if (const auto* error = std::get_if<storage::StoreError>(&value))
        throw std::runtime_error(error->code + ": " + error->message);
    return std::get<T>(std::move(value));
}

std::filesystem::path path(const juce::File& file)
{
    const auto text = file.getFullPathName().toStdString();
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

class Workflow final : public juce::Timer {
public:
    explicit Workflow(std::function<void(bool, juce::String)> completion)
        : completion_(std::move(completion)), controller_(std::make_unique<DesktopController>(folder_))
    {
        controller_->createDemo();
        startTimerHz(50);
    }

    ~Workflow() override
    {
        stopTimer();
        controller_.reset();
        folder_.deleteRecursively();
    }

private:
    std::string head() const
    {
        const auto& repository = controller_->versionRepository();
        require(repository && repository->head, "Expected a version head: " + controller_->versionStatus().toStdString());
        return *repository->head;
    }

    double gain() const { return controller_->snapshot().project->tracks.at(track_).gainDb; }

    void makeUnavailableBranch()
    {
        version::GitRepository repository(path(controller_->folder()));
        success(repository.createBranch({ "unavailable", controller_->versionRepository()->branch, merged_ }));
        const auto candidate = success(repository.prepareWorkspace("unavailable", merged_));
        auto model = candidate.stored.project;
        model.timeSignatures.push_back({ "off-bar-meter", { 960 }, 6, 8 });

        storage::ProjectStore target(candidate.folder);
        const auto saved = success(target.save({ std::make_shared<const project::Project>(model), "unavailable", 0 }, candidate.stored.documentHash));
        success(version::GitRepository(candidate.folder).commitSaved({ saved.documentHash, "unavailable", "실행 미지원 기준", merged_, author_ }));
    }

    void timerCallback() override
    {
        try {
            require(juce::Time::getMillisecondCounterHiRes() < deadline_, "Version merge workflow timed out");
            if (controller_->busy() || controller_->recoveryWriting()) return;

            require(!controller_->audioDeviceOpen() && !controller_->inputActive(), "Version workflow opened an audio device");
            switch (stage_) {
            case 0:
                require(controller_->snapshot().project->tracks.size() == 2, "Demo did not open");
                track_ = controller_->snapshot().project->trackOrder.front();
                controller_->save(); ++stage_; break;
            case 1:
                require(!controller_->dirty(), "Base document not saved");
                controller_->initialiseVersions(); ++stage_; break;
            case 2:
                controller_->commitVersion(author_, "공통 기준"); ++stage_; break;
            case 3:
                initial_ = head(); controller_->createBranch("variation"); ++stage_; break;
            case 4:
                require(controller_->editMixer(track_, { -3, 0, false, false }, controller_->snapshot()), "Current edit failed");
                controller_->save(); ++stage_; break;
            case 5:
                controller_->commitVersion(author_, "현재 볼륨"); ++stage_; break;
            case 6:
                left_ = head(); require(left_ != initial_, "Current commit did not advance");
                controller_->switchBranch("variation"); ++stage_; break;
            case 7:
                require(head() == initial_ && controller_->editMixer(track_, { -6, 0, false, false }, controller_->snapshot()), "Feature edit failed");
                controller_->save(); ++stage_; break;
            case 8:
                controller_->commitVersion(author_, "상대 볼륨"); ++stage_; break;
            case 9:
                right_ = head(); require(right_ != initial_ && right_ != left_, "Feature commit wrong");
                controller_->switchBranch("main"); ++stage_; break;
            case 10:
                require(gain() == -3 && head() == left_, "Current branch not restored");
                controller_->compareVersions(initial_, left_); ++stage_; break;
            case 11:
                require(controller_->versionComparison() && controller_->versionComparison()->changes.size() == 1
                    && controller_->versionComparison()->changes.front().property == "/gainDb", "Actual version diff was not returned");
                require(controller_->editMasterGain(-4, controller_->snapshot()), "Unsaved source edit failed");
                before_ = controller_->snapshot();
                controller_->previewVersionMerge("variation"); ++stage_; break;
            case 12: {
                const auto& preview = controller_->mergePreview();
                require(preview && preview->baseCommit == initial_ && preview->result.conflicts.size() == 1
                    && !preview->result.project, "Expected a conflict in fixed parents");
                const auto conflictPath = preview->result.conflicts.front().path;
                controller_->resolveVersionMerge({ conflictPath, std::vector<project::Id> { "not-an-order-conflict" } });
                require(!controller_->busy() && controller_->mergePreview()->result.conflicts.front().path == conflictPath,
                    "An unsupported order choice hid the current conflict");
                controller_->resolveVersionMerge({ conflictPath, project::MergeSide::right });
                ++stage_; break;
            }
            case 13: {
                const auto& preview = controller_->mergePreview();
                require(preview && preview->result.project && preview->result.project->masterGainDb == 0, "Resolved document leaked current WIP");
                controller_->commitVersionMerge("merge/result", author_, "두 부모 검증");
                require(controller_->editingLocked() && !controller_->execute(project::Undo {}), "Candidate publication allowed editing");
                ++stage_; break;
            }
            case 14:
                require(controller_->mergeCommit() && controller_->snapshot().project == before_.project
                    && controller_->canUndo() && controller_->dirty() && head() == left_, "Merge publication changed active editor or parent");
                merged_ = controller_->mergeCommit()->commit;
                controller_->switchBranch("merge/result"); ++stage_; break;
            case 15:
                require(head() == merged_ && gain() == -6 && controller_->snapshot().project->masterGainDb == 0
                    && !controller_->mergePreview() && !controller_->versionHistory().empty()
                    && controller_->versionHistory().front().parents == std::vector<std::string> { left_, right_ }, "Opened result did not contain selected values and both parents");
                require(success(storage::ProjectStore(path(folder_)).load()).project.masterGainDb == -4, "Branch switch did not preserve the original WIP");
                makeUnavailableBranch();
                before_ = controller_->snapshot();
                controller_->previewVersionMerge("unavailable"); ++stage_; break;
            case 16:
                require(controller_->mergePreview() && controller_->mergePreview()->result.project, "Unsupported model should still be a valid merge document");
                controller_->commitVersionMerge("rejected-engine", author_, "실행 검증 실패"); ++stage_; break;
            case 17:
                require(!controller_->mergeCommit() && controller_->snapshot().project == before_.project && head() == merged_
                    && controller_->versionReviewStatus().contains(juce::String::fromUTF8("실행 후보 검증 실패")), "Failed runtime changed editor or published a result");
                require(!std::holds_alternative<std::string>(version::GitRepository(path(controller_->folder())).branchHead("rejected-engine")), "Failed runtime exposed a result ref");
                controller_->branchFromVersion("past", initial_); ++stage_; break;
            case 18:
                controller_->switchBranch("past"); ++stage_; break;
            case 19:
                require(head() == initial_ && gain() == 0 && !controller_->dirty(), "Historical branch did not open the initial version");
                stopTimer();
                completion_(true, "Native version comparison, resolution, two-parent result, WIP preservation, engine rejection and historical reopen passed");
                ++stage_; break;
            default: break;
            }
        } catch (const std::exception& error) {
            stopTimer();
            completion_(false, juce::String::fromUTF8(error.what()));
        }
    }

    std::function<void(bool, juce::String)> completion_;
    juce::File folder_ = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("ayotbi-merge-ui-" + juce::Uuid().toString());
    std::unique_ptr<DesktopController> controller_;
    version::Author author_ { "병합 검증", "test@example.invalid" };
    project::Id track_;
    project::ProjectSnapshot before_;
    std::string initial_, left_, right_, merged_;
    int stage_ = 0;
    double deadline_ = juce::Time::getMillisecondCounterHiRes() + 90000;
};

}

std::unique_ptr<juce::Timer> startVersionMergeWorkflow(std::function<void(bool, juce::String)> completion)
{
    return std::make_unique<Workflow>(std::move(completion));
}

}
