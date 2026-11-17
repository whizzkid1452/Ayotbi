#include "SourceControlWorkflow.h"

#include "desktop/DesktopController.h"
#include "desktop/ScmChanges.h"
#include "desktop/SourceControlPanel.h"
#include "storage/JuceFilePath.h"
#include "process/Command.h"
#include "version/RemoteSync.h"

namespace ayotbi::desktop::testing {
namespace {

void require(bool value, const std::string& message) { if (!value) throw std::runtime_error(message); }

// Drives the VS Code style source control view against a real Git repository:
// author identity from Git settings, the change list, and committing from the message box.
class Workflow final : public juce::Timer {
public:
    explicit Workflow(std::function<void(bool, juce::String)> completion) : completion_(std::move(completion))
    {
        controller_ = std::make_unique<DesktopController>(folder_);
        controller_->createDemo();
        startTimerHz(50);
    }

    ~Workflow() override
    {
        stopTimer();
        panel_.reset();
        controller_.reset();
        folder_.deleteRecursively();
    }

private:
    void timerCallback() override
    {
        try {
            require(juce::Time::getMillisecondCounterHiRes() < deadline_, "Source control workflow timed out at stage " + std::to_string(stage_));
            if (controller_->busy()) return;
            switch (stage_) {
            case 0:
                if (controller_->snapshot().project->tracks.size() != 2) return;
                controller_->save();
                ++stage_;
                break;
            case 1:
                require(!controller_->dirty(), "Demo save failed");
                controller_->initialiseVersions();
                ++stage_;
                break;
            case 2:
                require(controller_->versionRepository() && controller_->versionRepository()->initialised, "Initialisation failed");
                controller_->setVersionAuthor(author_, [this](bool saved) { authorSaved_ = saved; });
                ++stage_;
                break;
            case 3: {
                if (!authorSaved_) return;
                require(controller_->versionAuthor() && controller_->versionAuthor()->name == author_.name, "Author was not kept by the controller");
                const auto configured = version::GitRepository(storage::filePath(folder_)).configuredAuthor();
                const auto* stored = std::get_if<std::optional<version::Author>>(&configured);
                require(stored && *stored && (*stored)->name == author_.name && (*stored)->email == author_.email,
                    "Author was not stored in the repository settings");
                panel_ = std::make_unique<SourceControlPanel>(*controller_);
                panel_->setSize(300, 600);
                panel_->setMessage(juce::String::fromUTF8("첫 버전"));
                panel_->commit();
                ++stage_;
                break;
            }
            case 4: {
                if (!controller_->versionRepository()->head) return;
                first_ = *controller_->versionRepository()->head;
                if (panel_->message().isNotEmpty()) return;
                const auto source = controller_->snapshot();
                require(controller_->renameTrack(source.project->trackOrder.front(), juce::String::fromUTF8("새 이름"), source), "Rename failed");
                controller_->refreshWorkingChanges();
                ++stage_;
                break;
            }
            case 5: {
                controller_->refreshWorkingChanges();
                if (!controller_->workingChangesCurrent()) return;
                const auto rows = summariseChanges(controller_->workingChanges(), *controller_->snapshot().project);
                require(rows.size() == 1 && rows.front().letter == 'M' && rows.front().label == juce::String::fromUTF8("새 이름")
                    && rows.front().object.kind == project::MusicObjectKind::track, "Change list did not show the renamed track");
                panel_->refreshRows();
                require(panel_->changeCount() == 1, "Source control view did not count the change");
                panel_->setMessage({});
                panel_->commit();
                require(controller_->versionRepository()->head == first_ && !controller_->busy(), "An empty message committed");
                panel_->setMessage(juce::String::fromUTF8("트랙 이름 변경"));
                panel_->commit();
                ++stage_;
                break;
            }
            case 6: {
                if (controller_->versionRepository()->head == first_) return;
                require(!controller_->dirty() && controller_->versionHistory().size() == 2
                    && controller_->versionHistory().front().author.name == author_.name
                    && controller_->versionHistory().front().message == "트랙 이름 변경", "Commit from the view failed: "
                        + controller_->versionStatus().toStdString());
                controller_->refreshWorkingChanges();
                ++stage_;
                break;
            }
            case 7:
                controller_->refreshWorkingChanges();
                if (!controller_->workingChangesCurrent()) return;
                require(controller_->workingChanges().empty(), "Changes remained after committing");
                panel_->refreshRows();
                require(panel_->changeCount() == 0, "Source control view kept committed changes");
                {
                    // Pretend the server has only the first commit: the remote link targets main and the tracking ref
                    // points at the first commit, so HEAD is one commit ahead without contacting any server.
                    const version::RemoteLink link { "https://collaboration.example", "123e4567-e89b-42d3-a456-426614174000", "main", {} };
                    const auto saved = version::saveRemoteLink(storage::filePath(folder_), link);
                    require(std::holds_alternative<std::monostate>(saved), "Remote link fixture failed");
                    process::Command update;
                    update.workingDirectory = storage::filePath(folder_);
                    update.arguments = { version::discoverTools().git.string(), "--git-dir=" + (storage::filePath(folder_) / ".git").string(),
                        "update-ref", version::trackingReference(link), first_ };
                    require(process::run(update).succeeded(), "Tracking ref fixture failed");
                }
                controller_->loadRemoteConnection();
                ++stage_;
                break;
            case 8:
                if (!controller_->remoteLinkLoaded()) return;
                require(controller_->remoteTracksCurrentBranch(), "Remote link did not track the current branch");
                controller_->refreshRemoteCounts();
                ++stage_;
                break;
            case 9:
                if (!controller_->remoteCounts()) return;
                require(*controller_->remoteCounts() == std::pair { 0, 1 }, "Ahead/behind counts are wrong");
                {
                    const auto source = controller_->snapshot();
                    committed_ = *source.project;
                    discarded_ = source.project->trackOrder.back();
                    const auto& track = source.project->tracks.at(discarded_);
                    require(controller_->editMixer(discarded_, { track.gainDb - 6.0, track.pan, true, track.solo }, source), "Edit before discard failed");
                    require(controller_->renameTrack(source.project->trackOrder.front(), juce::String::fromUTF8("남길 이름"), controller_->snapshot()),
                        "Second edit before discard failed");
                }
                controller_->discardWorkingChange(project::MusicObject { project::MusicObjectKind::track, discarded_, {} });
                ++stage_;
                break;
            case 10: {
                const auto& track = controller_->snapshot().project->tracks.at(discarded_);
                if (!(track == committed_.tracks.at(discarded_))) return;
                require(controller_->snapshot().project->tracks.at(controller_->snapshot().project->trackOrder.front()).name == "남길 이름",
                    "Discarding one track also reverted another");
                require(controller_->execute(project::Undo {}) && controller_->snapshot().project->tracks.at(discarded_).muted,
                    "Undo did not restore the discarded change");
                controller_->discardWorkingChange(std::nullopt);
                ++stage_;
                break;
            }
            case 11:
                if (!(*controller_->snapshot().project == committed_)) return;
                controller_->createAndSwitchBranch("variation-b");
                ++stage_;
                break;
            case 12:
                if (controller_->versionRepository()->branch != "variation-b") {
                    require(controller_->busy() || controller_->branchList().size() >= 2, "Branch creation did not start: "
                        + controller_->branchStatus().toStdString());
                    return;
                }
                require(controller_->versionRepository()->head && *controller_->versionRepository()->head != first_,
                    "New branch did not start at HEAD");
                stopTimer();
                require(!controller_->remoteTracksCurrentBranch(), "A new branch was treated as tracking the remote main branch");
                completion_(true, "Source control view passed: Git author settings, change list, empty message rejection, "
                    "commit from the message box, local ahead/behind counts, per-object and full discard with Undo, and create-and-switch branch");
                break;
            default:
                throw std::runtime_error("Invalid stage");
            }
        } catch (const std::exception& error) {
            stopTimer();
            completion_(false, juce::String::fromUTF8(error.what()));
        }
    }

    std::function<void(bool, juce::String)> completion_;
    juce::File folder_ { juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("ayotbi-scm-" + juce::Uuid().toString()) };
    std::unique_ptr<DesktopController> controller_;
    std::unique_ptr<SourceControlPanel> panel_;
    version::Author author_ { "검증 사용자", "test@example.invalid" };
    bool authorSaved_ = false;
    std::string first_;
    project::Project committed_;
    project::Id discarded_;
    int stage_ = 0;
    const double deadline_ = juce::Time::getMillisecondCounterHiRes() + 90000.0;
};

}

std::unique_ptr<juce::Timer> startSourceControlWorkflow(std::function<void(bool, juce::String)> completion)
{
    return std::make_unique<Workflow>(std::move(completion));
}

}
