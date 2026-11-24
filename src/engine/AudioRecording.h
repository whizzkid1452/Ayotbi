#pragma once

#include "TracktionProjectRuntime.h"
#include "PluginLatency.h"
#include "RecordingCountIn.h"

#include <atomic>

namespace ayotbi::engine {

enum class RecordingFault { none, writeBacklog, diskWrite, engineWarning, deviceLost, deadline, inputOverrun, pluginLatencyChanged };

// The pinned engine exposes recording queue/disk failures through its logger.
// Keep this translation at the engine boundary until a typed failure API exists.
class RecordingDiagnostics final : private juce::Logger {
public:
    RecordingDiagnostics();
    ~RecordingDiagnostics() override;
    void clear();
    void report(RecordingFault);
    [[nodiscard]] RecordingFault fault() const;
private:
    void logMessage(const juce::String&) override;
    juce::Logger* previous_ = nullptr;
    std::atomic<RecordingFault> fault_ { RecordingFault::none };
};

inline constexpr int maxRecordingInputChannels = 32;
inline constexpr double minCycleRecordingSeconds = 2.0;

struct AudioDeviceConfiguration {
    juce::String type, input, output;
    int channels = 1;
    int sampleRate = 48000;
    int blockSize = 256;
    double manualAdjustmentMs = 0;
};

[[nodiscard]] juce::Result configureAudioInput(tracktion::engine::Engine&, const AudioDeviceConfiguration&);
[[nodiscard]] juce::Result validateAudioDeviceConfiguration(const AudioDeviceConfiguration&);

struct RecordedAudioTake {
    juce::File file;
    project::Id trackId;
    double startSeconds = 0;
    double offsetSeconds = 0;
    double lengthSeconds = 0;
};
struct AudioRecordingResult {
    std::vector<RecordedAudioTake> takes;
    RecordingFault fault = RecordingFault::none;
    juce::String warning;
};

class AudioRecording final : private tracktion::engine::TransportControl::Listener, private juce::Timer {
public:
    AudioRecording(tracktion::engine::Engine&, RecordingDiagnostics&);
    ~AudioRecording() override;
    // Device configuration is separate, allowing the same path to accept physical
    // and hosted devices. The Edit must remain alive until detach().
    [[nodiscard]] juce::Result start(tracktion::engine::Edit&, const project::Id& target,
        const juce::File& destination, const AudioDeviceConfiguration&, bool record, bool monitor, RecordingCountIn = RecordingCountIn::off,
        std::optional<double> stopAtSeconds = {}, std::optional<tracktion::TimeRange> cycle = {});
    [[nodiscard]] juce::Result start(tracktion::engine::Edit&, const std::vector<project::Id>& targets,
        const juce::File& destination, const AudioDeviceConfiguration&, bool record, bool monitor, RecordingCountIn = RecordingCountIn::off,
        std::optional<double> stopAtSeconds = {}, std::optional<tracktion::TimeRange> cycle = {},
        std::function<juce::Result()> attachCompanion = {});
    void stop();
    void detach();
    [[nodiscard]] bool active() const { return edit_ != nullptr; }
    [[nodiscard]] bool recording() const { return recording_; }
    std::function<void()> onStopping;
    std::function<void(AudioRecordingResult)> onFinished;

private:
    void recordingAboutToStart(tracktion::engine::InputDeviceInstance&, tracktion::engine::EditItemID) override;
    void recordingFinished(tracktion::engine::InputDeviceInstance&, tracktion::engine::EditItemID,
        const juce::ReferenceCountedArray<tracktion::engine::Clip>&) override;
    void timerCallback() override;
    tracktion::engine::Engine& engine_;
    RecordingDiagnostics& diagnostics_;
    tracktion::engine::Edit* edit_ = nullptr;
    struct Input {
        project::Id track;
        tracktion::engine::EditItemID item;
        bool started = false;
        bool finished = false;
    };
    std::map<juce::String, Input> inputs_;
    AudioRecordingResult collected_;
    bool recording_ = false;
    bool finished_ = false;
    bool stopRequested_ = false;
    int initialXruns_ = 0;
    juce::String audioDeviceName_;
    double sampleRate_ = 0;
    double startedMs_ = 0;
    std::optional<double> stopAtSeconds_;
    std::optional<AudioRecordingResult> pending_;
    std::vector<tracktion::engine::Clip::Ptr> captured_;
    struct PendingStart { bool record = false; };
    std::shared_ptr<PendingStart> pendingStart_;
    InputLatencyGuard latencyGuard_;
    JUCE_DECLARE_WEAK_REFERENCEABLE(AudioRecording)
};

}
