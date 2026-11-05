#include "DesktopWorkflow.h"
#include "desktop/DesktopController.h"
#include <juce_audio_utils/juce_audio_utils.h>

#include <cmath>

namespace ayotbi::desktop::testing {
namespace {

void require(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }

class Workflow final : public juce::Timer {
public:
    explicit Workflow(std::function<void(bool, juce::String)> completion)
        : folder_(fixture_.folder),
          controller_(folder_.getChildFile("song")), completion_(std::move(completion))
    {
        formats_.registerBasicFormats();
        controller_.createDemo();
        startTimerHz(50);
    }
    ~Workflow() override { stopTimer(); }

private:
    void timerCallback() override
    {
        try {
            require(juce::Time::getMillisecondCounter() - started_ < 20000, "Desktop workflow exceeded 20 seconds");
            if (controller_.busy()) return;
            require(!controller_.audioDeviceOpen(), "Editing opened an audio device without a Play request");
            const auto current = controller_.snapshot();
            switch (phase_) {
                case 0: {
                    if (current.project->tracks.size() != 2 || current.project->assets.size() != 2)
                        throw std::runtime_error("Demo import failed: " + controller_.status().toStdString());
                    std::set<int> sampleRates;
                    for (const auto& [hash, asset] : current.project->assets) { (void)hash; sampleRates.insert(asset.sampleRateHz); }
                    require(sampleRates == std::set<int> { 44100, 48000 }, "Original sample rates were not preserved");
                    controller_.seek(3.25);
                    require(std::abs(controller_.positionSeconds() - 3.25) < 0.001, "Seek position did not reach the engine");
                    require(controller_.execute(project::Undo {}) && controller_.snapshot().project->tracks.empty(), "Import Undo is not atomic");
                    require(controller_.execute(project::Redo {}) && controller_.snapshot().project->tracks.size() == 2, "Import Redo lost tracks");
                    const auto audio = controller_.audioFile(current.project->assets.begin()->first);
                    storage::ProjectStore other(folder_.getChildFile("cancelled").getFullPathName().toStdString());
                    const auto cancelled = importAudio(audio, folder_.getChildFile("scratch"), other, [] { return true; });
                    require(std::holds_alternative<storage::StoreError>(cancelled), "Cancelled import published audio");
                    require(!folder_.getChildFile("cancelled/assets").exists(), "Cancelled import published an asset directory");
                    const auto invalid = importAudio(folder_.getChildFile("absent.wav"), folder_.getChildFile("scratch"), other);
                    require(std::holds_alternative<storage::StoreError>(invalid), "Missing source was accepted");
                    require(!folder_.getChildFile("scratch").findChildFiles(juce::File::findFiles, false, "*.wav").size(), "Import left an incomplete temporary WAV");
                    controller_.save();
                    const auto pending = controller_.snapshot();
                    auto track = pending.project->tracks.begin()->second;
                    track.name = "Edit during save";
                    require(controller_.execute(project::Apply { { project::Put<project::Track> { pending.project->tracks.begin()->first, track, project::PutMode::replace } } }), "Edit during save failed");
                    ++phase_;
                    break;
                }
                case 1:
                    require(controller_.dirty(), "Earlier save marked a newer edit clean");
                    controller_.save(); ++phase_; break;
                case 2:
                    require(!controller_.dirty(), "Completed save left the same revision dirty");
                    generation_ = current.generation;
                    controller_.open(folder_.getChildFile("missing")); ++phase_; break;
                case 3:
                    require(current.generation == generation_ && current.project->tracks.size() == 2, "Failed open replaced the active song");
                    controller_.open(folder_.getChildFile("song")); ++phase_; break;
                case 4: {
                    require(current.generation != generation_ && current.project->tracks.size() == 2, "Stored project did not reopen");
                    require(!controller_.canUndo() && !controller_.dirty(), "Reopen carried history or dirty state");
                    generation_ = current.generation;
                    controller_.open(folder_.getChildFile("song"));
                    auto track = current.project->tracks.begin()->second;
                    track.name = "Edit during open";
                    require(controller_.execute(project::Apply { { project::Put<project::Track> { current.project->tracks.begin()->first, track, project::PutMode::replace } } }), "Edit during open failed");
                    ++phase_;
                    break;
                }
                case 5:
                    require(current.generation == generation_ && controller_.dirty(), "Stale open replaced an edit made during loading");
                    require(current.project->tracks.begin()->second.name == "Edit during open", "Stale open lost a track edit");
                    controller_.save(); ++phase_; break;
                case 6: {
                    require(!controller_.dirty(), "Final edited project was not saved");
                    thumbnail_ = std::make_unique<juce::AudioThumbnail>(512, formats_, cache_);
                    thumbnail_->setSource(new juce::FileInputSource(controller_.audioFile(current.project->assets.begin()->first)));
                    ++phase_;
                    break;
                }
                case 7:
                    if (!thumbnail_->isFullyLoaded()) return;
                    require(thumbnail_->getApproximatePeak() > 0.01f, "Waveform worker did not read the imported asset");
                    stopTimer(); completion_(true, "Mixed sample rates, async import/save/open, Undo, seek, cancellation and waveform passed");
                    ++phase_; break;
                default: break;
            }
        } catch (const std::exception& error) {
            stopTimer(); completion_(false, error.what());
        }
    }

    struct Fixture {
        juce::File folder;
        ~Fixture() { folder.deleteRecursively(); }
    } fixture_ { juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("ayotbi-workflow-" + juce::Uuid().toString()) };
    juce::File folder_;
    DesktopController controller_;
    std::function<void(bool, juce::String)> completion_;
    juce::AudioFormatManager formats_;
    juce::AudioThumbnailCache cache_ { 2 };
    std::unique_ptr<juce::AudioThumbnail> thumbnail_;
    project::Id generation_;
    int phase_ = 0;
    juce::uint32 started_ = juce::Time::getMillisecondCounter();
};

}

std::unique_ptr<juce::Timer> startWorkflow(std::function<void(bool, juce::String)> completion)
{
    return std::make_unique<Workflow>(std::move(completion));
}

}
