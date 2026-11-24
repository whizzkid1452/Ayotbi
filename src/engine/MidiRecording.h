#pragma once

#include "TracktionProjectRuntime.h"
#include "project/AudioClipEdit.h"
#include "PluginLatency.h"
#include "RecordingCountIn.h"

namespace ayotbi::engine {
class MidiRecoveryCapture;

struct MidiBackup { std::string id; std::vector<char> bytes; };
struct MidiRecordingResult {
    project::Apply commands;
    std::vector<MidiBackup> backups;
    std::optional<storage::StoreError> error;
    bool interrupted = false;
};

class MidiRecording final : private tracktion::engine::TransportControl::Listener, private juce::Timer {
public:
    explicit MidiRecording(tracktion::engine::Engine&);
    ~MidiRecording() override;
    [[nodiscard]] juce::Result start(tracktion::engine::Edit&, const project::ProjectSnapshot&,
        const juce::String& inputId, const project::Id& trackId, bool record, RecordingCountIn = RecordingCountIn::off,
        std::optional<double> stopAtSeconds = {}, std::optional<tracktion::TimeRange> cycle = {});
    [[nodiscard]] bool canRecoverPerformance() const;
    [[nodiscard]] juce::Result recoverPerformance(const project::ProjectSnapshot&);
    [[nodiscard]] juce::Result attachToRecording(tracktion::engine::Edit&, const project::ProjectSnapshot&,
        const juce::String& inputId, const project::Id& trackId, std::optional<tracktion::TimeRange> cycle,
        std::function<void()> stopTransport);
    void transportStopping();
    void stop();
    void detach();
    [[nodiscard]] bool active() const { return edit_ != nullptr; }
    [[nodiscard]] bool recording() const { return record_; }
    [[nodiscard]] bool usesInput(const juce::String& device) const
    {
        return active() && input_ && input_->getDeviceID() == device;
    }
    [[nodiscard]] storage::StoreResult<std::optional<MidiBackup>> recoveryBackup();
    [[nodiscard]] const project::Id& recoveryTrack() const { return target_; }
    [[nodiscard]] project::Ticks recoveryPosition() const;
    std::function<void(MidiRecordingResult)> onFinished;

private:
    [[nodiscard]] juce::Result begin(tracktion::engine::Edit&, const project::ProjectSnapshot&,
        const juce::String&, const project::Id&, bool record, RecordingCountIn,
        std::optional<double> stopAtSeconds, std::optional<tracktion::TimeRange>,
        std::function<void()> stopTransport);
    void recordingStarted(tracktion::engine::SyncPoint, std::optional<tracktion::TimeRange>) override;
    void recordingAboutToStart(tracktion::engine::InputDeviceInstance&, tracktion::engine::EditItemID) override;
    void recordingFinished(tracktion::engine::InputDeviceInstance&, tracktion::engine::EditItemID,
        const juce::ReferenceCountedArray<tracktion::engine::Clip>&) override;
    void timerCallback() override;
    void panic();
    tracktion::engine::Engine& engine_;
    tracktion::engine::Edit* edit_ = nullptr;
    std::shared_ptr<tracktion::engine::MidiInputDevice> input_;
    project::ProjectSnapshot source_;
    project::Id target_;
    tracktion::engine::EditItemID targetItem_;
    bool record_ = false, captureStarted_ = false, stopRequested_ = false;
    double startedMs_ = 0;
    std::optional<double> stopAtSeconds_;
    std::optional<tracktion::TimeRange> cycle_;
    std::optional<double> cycleStop_;
    std::optional<MidiRecordingResult> pending_;
    std::vector<tracktion::engine::Clip::Ptr> captured_;
    struct PendingStart {};
    std::shared_ptr<PendingStart> start_;
    std::function<void()> stopTransport_;
    InputLatencyGuard latencyGuard_;
    std::unique_ptr<MidiRecoveryCapture> recovery_;
    std::unique_ptr<MidiRecoveryCapture> monitored_;
    std::optional<storage::StoreError> recoveryError_;
    JUCE_DECLARE_WEAK_REFERENCEABLE(MidiRecording)
};

}
