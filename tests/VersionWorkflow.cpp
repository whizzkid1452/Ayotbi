#include "VersionWorkflow.h"
#include "desktop/DesktopController.h"
#include "storage/FileIO.h"

namespace ayotbi::desktop::testing {
namespace {
void require(bool value, const std::string& message) { if (!value) throw std::runtime_error(message); }
class Workflow final : public juce::Timer {
public:
    explicit Workflow(std::function<void(bool, juce::String)> completion) : completion_(std::move(completion))
    { controller_ = std::make_unique<DesktopController>(folder_); controller_->createDemo(); startTimerHz(50); }
    ~Workflow() override { stopTimer(); controller_.reset(); folder_.deleteRecursively(); }
private:
    void timerCallback() override
    {
        try {
            require(juce::Time::getMillisecondCounterHiRes() < deadline_, "Version controller workflow timed out");
            if (controller_->busy()) return;
            switch (stage_) {
            case 0:
                require(controller_->snapshot().project->tracks.size() == 2, "Version demo failed: " + controller_->status().toStdString());
                controller_->save(); ++stage_; break;
            case 1: {
                require(!controller_->dirty() && controller_->savedDocumentHash(), "Version source not saved");
                savedHash_ = *controller_->savedDocumentHash(); savedModel_ = controller_->snapshot();
                controller_->initialiseVersions();
                require(controller_->editingLocked() && !controller_->execute(project::Undo {}), "Initialisation allowed editing");
                ++stage_; break;
            }
            case 2:
                require(controller_->versionRepository() && controller_->versionRepository()->initialised && !controller_->versionRepository()->head,
                    "Controller Git initialisation failed: " + controller_->versionStatus().toStdString());
                controller_->commitVersion({ "검증 사용자", "test@example.invalid" }, "첫 저장 버전");
                require(controller_->editingLocked() && !controller_->execute(project::Undo {}), "Commit allowed editing"); ++stage_; break;
            case 3: {
                require(controller_->versionHistory().size() == 1, "First controller commit failed: " + controller_->versionStatus().toStdString());
                first_ = controller_->versionHistory().front().commit;
                require(controller_->snapshot().project == savedModel_.project && controller_->canUndo() && !controller_->dirty()
                    && controller_->savedDocumentHash() == savedHash_, "Commit changed model/Undo/save identity");
                const auto& model = *controller_->snapshot().project;
                require(controller_->execute(project::Apply { { project::SetSettings { "두 번째 프로젝트", model.ticksPerQuarter, model.sampleRateHz, model.masterGainDb } } }), "Edit after commit failed");
                controller_->commitVersion({ "검증 사용자", "test@example.invalid" }, "저장 전 거절");
                require(!controller_->busy() && controller_->versionRepository()->head == first_, "Dirty edit committed");
                controller_->save(); ++stage_; break;
            }
            case 4:
                require(!controller_->dirty(), "Second save failed"); controller_->commitVersion({ "검증 사용자", "test@example.invalid" }, "두 번째 저장 버전"); ++stage_; break;
            case 5: {
                require(controller_->versionHistory().size() == 2 && controller_->versionHistory().front().parents == std::vector<std::string> { first_ },
                    "Second controller commit/history failed: " + controller_->versionStatus().toStdString());
                const auto head = controller_->versionRepository()->head;
                require(controller_->execute(project::Undo {}) && controller_->snapshot().project->name == savedModel_.project->name
                    && controller_->dirty() && controller_->versionRepository()->head == head, "Editor Undo moved Git history");
                controller_->execute(project::Redo {});
                require(!controller_->audioDeviceOpen() && !controller_->inputActive(), "Git workflow opened audio input/output");
                stopTimer(); completion_(true, "Native Git workflow passed: save/init/commit/history, editing lock, dirty rejection, parent binding and independent Undo"); break;
            }
            default: throw std::runtime_error("Invalid test phase");
            }
        } catch (const std::exception& error) { stopTimer(); completion_(false, juce::String::fromUTF8(error.what())); }
    }
    std::function<void(bool, juce::String)> completion_;
    juce::File folder_ = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(juce::String::fromUTF8("ayotbi-버전-검증-") + juce::Uuid().toString());
    std::unique_ptr<DesktopController> controller_; int stage_ = 0;
    double deadline_ = juce::Time::getMillisecondCounterHiRes() + 60000;
    std::string savedHash_, first_; project::ProjectSnapshot savedModel_;
};
}
std::unique_ptr<juce::Timer> startVersionWorkflow(std::function<void(bool, juce::String)> completion) { return std::make_unique<Workflow>(std::move(completion)); }
}
