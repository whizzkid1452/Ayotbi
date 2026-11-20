#include "RecoveryWorkflow.h"
#include "desktop/DesktopController.h"
#include "desktop/RecoveryPanel.h"

#include <cmath>
#include <cstring>

namespace ayotbi::desktop::testing {
namespace {
void require(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
template<class T> T stored(storage::StoreResult<T> value)
{
    if (const auto* error = std::get_if<storage::StoreError>(&value)) throw std::runtime_error(error->code + ": " + error->message);
    return std::get<T>(std::move(value));
}
class Workflow final : public juce::Timer {
public:
    explicit Workflow(std::function<void(bool, juce::String)> completion) : completion_(std::move(completion))
    { controller_ = std::make_unique<DesktopController>(folder_); controller_->createDemo(); startTimerHz(50); }
    ~Workflow() override { stopTimer(); recoveryPanel_.reset(); controller_.reset(); (void)folder_.deleteRecursively(); }
private:
    project::Id firstTrack() const { return controller_->snapshot().project->trackOrder.front(); }
    double gain() const { return controller_->snapshot().project->tracks.at(firstTrack()).gainDb; }
    void timerCallback() override
    {
        try {
            require(juce::Time::getMillisecondCounterHiRes() - started_ < 35000, "Recovery workflow deadline exceeded");
            if (controller_->busy() || controller_->recoveryWriting()) return;
            require(!controller_->audioDeviceOpen(), "Recovery opened an audio device");
            switch (phase_) {
                case 0:
                    require(controller_->snapshot().project->tracks.size() == 2, "Recovery demo not ready"); controller_->save(); ++phase_; break;
                case 1:
                    require(!controller_->dirty(), "Initial project was not saved"); document_ = folder_.getChildFile("project.json").loadFileAsString();
                    require(controller_->editMixer(firstTrack(), { -7, 0, false, false }, controller_->snapshot()), "Recovery edit failed");
                    before_ = controller_->snapshot(); controller_->saveRecovery(); ++phase_; break;
                case 2:
                    require(!controller_->recoveries().records.empty(), "Manual recovery was not written");
                    sequence_ = controller_->recoveries().records.front().sequence;
                    require(controller_->recoveries().records.front().kind == storage::RecoveryKind::pluginSnapshot
                        && controller_->snapshot().project == before_.project && controller_->snapshot().revision == before_.revision
                        && controller_->canUndo() && folder_.getChildFile("project.json").loadFileAsString() == document_, "Autosave changed project, revision or Undo");
                    controller_.reset(); controller_ = std::make_unique<DesktopController>(folder_); controller_->open(folder_); ++phase_; break;
                case 3:
                    if (controller_->recoveries().records.empty()) return;
                    require(!controller_->dirty() && std::abs(gain()) < 0.000001, "Recreated controller did not load the published version");
                    published_ = controller_->snapshot();
                    recoveryPanel_ = createRecoveryPanel(*controller_);
                    ++phase_; break;
                case 4: {
                    auto* restore = dynamic_cast<juce::TextButton*>(recoveryPanel_->findChildWithID("restore-recovery"));
                    require(restore != nullptr, "Restore action is missing from the recovery panel");
                    if (!restore->isEnabled()) return;

                    restore->triggerClick();
                    ++phase_; break;
                }
                case 5: {
                    auto* confirmation = dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent());
                    if (!confirmation) return;

                    confirmation->triggerButtonClick(juce::String::fromUTF8("취소"));
                    ++phase_; break;
                }
                case 6:
                    if (juce::Component::getCurrentlyModalComponent()) return;
                    require(controller_->snapshot().project == published_.project && controller_->snapshot().revision == published_.revision
                        && !controller_->dirty() && folder_.getChildFile("project.json").loadFileAsString() == document_,
                        "Cancelling recovery changed the active song or its published file");
                    recoveryPanel_.reset();
                    controller_->restoreRecovery(sequence_); ++phase_; break;
                case 7:
                    require(std::abs(gain() + 7) < 0.000001 && controller_->dirty()
                        && folder_.getChildFile("project.json").loadFileAsString() == document_, "Recovery did not open the autosave candidate or overwrote the published file");
                    require(!controller_->canCloseWithoutSaving(), "Recovered revision-zero project can close without a save prompt");
                    controller_->save(); ++phase_; break;
                case 8: {
                    require(!controller_->dirty(), "Recovered candidate could not be saved"); document_ = folder_.getChildFile("project.json").loadFileAsString(); before_ = controller_->snapshot();
                    auto broken = *before_.project;
                    storage::ProjectStore store(folder_.getFullPathName().toStdString());
                    project::Plugin unavailable;
                    unavailable.identifier = "VST3:Missing:RecoveryFixture:unknown";
                    const auto stateHash = stored(store.importPluginState(std::string_view("fx")));
                    unavailable.stateHash = stateHash;
                    broken.plugins.emplace("missing", unavailable); broken.tracks.at(firstTrack()).pluginChain.push_back("missing");
                    storage::RecoveryRecord invalid; invalid.source = { std::make_shared<const project::Project>(std::move(broken)), "unavailable", 0 };
                    const auto saved = stored(storage::RecoveryStore(folder_.getFullPathName().toStdString()).save(invalid));
                    require(juce::File(store.contentPath(storage::ContentKind::pluginState, stateHash).string()).replaceWithText("damaged"),
                        "Could not prepare a corrupt plugin snapshot");
                    controller_->restoreRecovery(saved.sequence); ++phase_; break;
                }
                case 9: {
                    require(controller_->snapshot().project == before_.project && controller_->snapshot().generation == before_.generation
                        && folder_.getChildFile("project.json").loadFileAsString() == document_, "Failed runtime recovery changed the active project");
                    storage::RecoveryRecord pending; pending.source = before_; pending.kind = storage::RecoveryKind::automationTake;
                    pending.automation = project::AutomationTake { "gain", { project::AutomationTarget::trackGain, firstTrack(), {} }, { 0 }, { 960 }, { { "begin", { { 0 }, -12 } }, { "end", { { 960 }, -3 } } }, "end" };
                    const auto saved = stored(storage::RecoveryStore(folder_.getFullPathName().toStdString()).save(pending)); controller_->restoreRecovery(saved.sequence); ++phase_; break;
                }
                case 10: {
                    require(controller_->snapshot().project->automation.contains("gain") && controller_->canUndo(), "Pending take was not recovered as one edit");
                    require(controller_->execute(project::Undo {}) && controller_->snapshot().project->automation.empty() && controller_->canRedo(), "Recovered take Undo failed");
                    before_ = controller_->snapshot(); bool reachedCapacity = false;
                    for (int index = 0; index < 5000; ++index) if (!controller_->execute(project::Apply {})) { reachedCapacity = true; break; }
                    require(reachedCapacity && controller_->recoveryWriting(), "Full request ledger did not start a durable checkpoint"); ++phase_; break;
                }
                case 11:
                    require(controller_->snapshot().generation != before_.generation && controller_->snapshot().revision == 0
                        && controller_->snapshot().project == before_.project && controller_->canRedo(), "Checkpoint lost model or Redo history");
                    require(!controller_->canCloseWithoutSaving(), "Dirty checkpoint lost its save/close guard");
                    controller_->open(folder_); require(!controller_->busy() && controller_->snapshot().project == before_.project, "Dirty checkpoint can be overwritten by Open");
                    require(controller_->execute(project::Redo {}) && controller_->snapshot().project->automation.contains("gain"), "Redo after checkpoint failed");
                    require(controller_->editMixer(firstTrack(), { -11, 0, false, false }, controller_->snapshot()), "Automatic recovery edit failed");
                    before_ = controller_->snapshot(); ++phase_; break;
                case 12: {
                    const auto& records = controller_->recoveries().records;
                    if (records.empty() || records.front().source.generation != before_.generation || records.front().source.revision != before_.revision) return;
                    require(records.front().kind == storage::RecoveryKind::pluginSnapshot && controller_->snapshot().project == before_.project
                        && controller_->snapshot().revision == before_.revision && controller_->canUndo()
                        && folder_.getChildFile("project.json").loadFileAsString() == document_, "Timed autosave changed editing state or published file");
                    auto midiModel = *before_.project; project::Track track; track.kind = project::TrackKind::midi; track.name = "미완료 MIDI";
                    midiModel.tracks.emplace("pending-midi", track); midiModel.trackOrder.push_back("pending-midi"); midiModel.routes.emplace("pending-output", project::Route { "pending-midi" });
                    juce::MidiMessageSequence sequence; sequence.addEvent(juce::MidiMessage(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(90)), 0));
                    sequence.addEvent(juce::MidiMessage(juce::MidiMessage::noteOff(1, 60), 240)); juce::MidiFile midi; midi.setTicksPerQuarterNote(960); midi.addTrack(sequence); juce::MemoryOutputStream bytes;
                    require(midi.writeTo(bytes), "Cannot encode MIDI export fixture"); const auto* data = static_cast<const char*>(bytes.getData());
                    storage::RecoveryRecord pending; pending.source = { std::make_shared<const project::Project>(std::move(midiModel)), "midi-fixture", 0 }; pending.kind = storage::RecoveryKind::midiTake;
                    pending.midi = storage::RecoveryMidi { "capture", "pending-midi", {}, { data, data + bytes.getDataSize() } };
                    exportedMidi_ = pending.midi->bytes;
                    const auto saved = stored(storage::RecoveryStore(folder_.getFullPathName().toStdString()).save(pending));
                    controller_->exportRecoveryMidi(saved.sequence, folder_.getChildFile(juce::String::fromUTF8("미완료 원본.mid"))); ++phase_; break;
                }
                case 13: {
                    const auto file = folder_.getChildFile(juce::String::fromUTF8("미완료 원본.mid")); auto input = file.createInputStream(); juce::MidiFile midi;
                    juce::MemoryBlock bytes; require(file.loadFileAsData(bytes) && bytes.getSize() == exportedMidi_.size() && std::memcmp(bytes.getData(), exportedMidi_.data(), exportedMidi_.size()) == 0, "Exported MIDI bytes differ from the preserved original");
                    require(input && midi.readFrom(*input) && midi.getNumTracks() == 1 && controller_->snapshot().project == before_.project
                        && folder_.getChildFile("project.json").loadFileAsString() == document_, "MIDI export failed or changed editing/published state");
                    stopTimer(); completion_(true, "Manual/timed recovery, restart, unchanged document/Undo, failed-plugin atomicity, pending automation Undo, capacity checkpoint/Redo, and MIDI original export passed"); ++phase_; break;
                }
                default: break;
            }
        } catch (const std::exception& error) { stopTimer(); completion_(false, juce::String::fromUTF8(error.what())); }
    }
    juce::File folder_ = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("ayotbi-recovery-ui-" + juce::Uuid().toString());
    std::function<void(bool, juce::String)> completion_; std::unique_ptr<DesktopController> controller_;
    std::unique_ptr<juce::Component> recoveryPanel_;
    project::ProjectSnapshot published_;
    project::ProjectSnapshot before_; juce::String document_; std::int64_t sequence_ = 0;
    std::vector<char> exportedMidi_;
    int phase_ = 0; double started_ = juce::Time::getMillisecondCounterHiRes();
};
}
std::unique_ptr<juce::Timer> startRecoveryWorkflow(std::function<void(bool, juce::String)> completion) { return std::make_unique<Workflow>(std::move(completion)); }
}
