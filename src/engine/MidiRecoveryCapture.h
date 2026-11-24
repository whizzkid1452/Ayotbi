#pragma once

#include "MidiRecording.h"

#include <array>
#include <deque>

namespace ayotbi::engine {
// One input instance serializes Consumer callbacks. The bounded queue transfers
// raw messages to the control thread; input callbacks never allocate or write files.
class MidiRecoveryCapture final : private tracktion::engine::InputDeviceInstance::Consumer {
public:
    MidiRecoveryCapture(tracktion::engine::InputDeviceInstance&, project::ProjectSnapshot,
        std::optional<tracktion::TimeRange> cycle = {});
    ~MidiRecoveryCapture() override;
    void setOrigin(project::Ticks origin) { origin_ = origin; }
    void drain();
    void drainRecent(double positionSeconds);
    [[nodiscard]] juce::MidiMessageSequence recentPerformance(double positionSeconds);
    [[nodiscard]] bool failed() const { return failed_.load(); }
    [[nodiscard]] storage::StoreResult<std::optional<MidiBackup>> snapshot();
    [[nodiscard]] project::Ticks origin() const { return origin_.value_or(project::Ticks {}); }
    [[nodiscard]] const juce::MidiMessageSequence& messages() const { return messages_; }
    [[nodiscard]] std::optional<project::Ticks> recordingTick(double seconds) const;
private:
    void handleIncomingMidiMessage(const juce::MidiMessage&, tracktion::engine::MPESourceID) override;
    struct Packet { double seconds = 0; int size = 0; std::array<juce::uint8, 1024> bytes; };
    static constexpr int queueSize = 4096;
    std::unique_ptr<std::array<Packet, queueSize>> packets_;
    juce::AbstractFifo fifo_ { queueSize };
    std::atomic_bool failed_ { false };
    juce::WeakReference<tracktion::engine::InputDeviceInstance> instance_;
    tracktion::engine::EditPlaybackContext& context_;
    project::ProjectSnapshot source_;
    std::optional<tracktion::TimeRange> cycle_;
    std::optional<project::Ticks> origin_;
    juce::MidiMessageSequence messages_;
    std::deque<juce::MidiMessage> recent_;
    std::size_t bytes_ = 0;
    std::string id_ = juce::Uuid().toString().toStdString();
};
}
