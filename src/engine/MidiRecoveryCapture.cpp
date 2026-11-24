#include "MidiRecoveryCapture.h"

#include <cmath>
#include <cstring>
#include <limits>

namespace ayotbi::engine {
namespace {
constexpr std::size_t maximumCaptureBytes = 8 * 1024 * 1024;
constexpr int maximumCaptureEvents = 100000;
constexpr double retrospectiveWindowSeconds = 30.0;
}

MidiRecoveryCapture::MidiRecoveryCapture(tracktion::engine::InputDeviceInstance& instance, project::ProjectSnapshot source,
    std::optional<tracktion::TimeRange> cycle)
    : packets_(std::make_unique<std::array<Packet, queueSize>>()), instance_(&instance), context_(instance.context),
      source_(std::move(source)), cycle_(cycle)
{ instance.addConsumer(this); }
MidiRecoveryCapture::~MidiRecoveryCapture() { if (instance_) instance_->removeConsumer(this); }
void MidiRecoveryCapture::handleIncomingMidiMessage(const juce::MidiMessage& message, tracktion::engine::MPESourceID)
{
    const int size = message.getRawDataSize();
    if (size < 1 || size > 1024) { failed_.store(true); return; }
    const auto write = fifo_.write(1);
    if (write.blockSize1 + write.blockSize2 != 1) { failed_.store(true); return; }
    const auto seconds = context_.globalStreamTimeToEditTimeUnlooped(message.getTimeStamp()).inSeconds();
    auto& packet = (*packets_)[static_cast<std::size_t>(write.blockSize1 ? write.startIndex1 : write.startIndex2)]; packet.seconds = seconds; packet.size = size;
    std::memcpy(packet.bytes.data(), message.getRawData(), static_cast<std::size_t>(size));
}
std::optional<project::Ticks> MidiRecoveryCapture::recordingTick(double seconds) const
{
    if (!std::isfinite(seconds)) return {};
    const auto& project = *source_.project;
    if (!cycle_) return project::ticksAtSeconds(project, std::max(0.0, seconds));

    const auto beginSeconds = cycle_->getStart().inSeconds();
    const auto duration = cycle_->getLength().inSeconds();
    const auto begin = project::ticksAtSeconds(project, beginSeconds);
    const auto end = project::ticksAtSeconds(project, cycle_->getEnd().inSeconds());
    if (!begin || !end || *begin >= *end || duration <= 0.0) return {};

    const auto elapsed = std::max(0.0, seconds - beginSeconds);
    const auto completed = std::floor(elapsed / duration);
    if (completed >= static_cast<double>(std::numeric_limits<std::int64_t>::max())) return {};

    const auto pass = static_cast<std::int64_t>(completed);
    const auto local = project::ticksAtSeconds(project, beginSeconds + std::fmod(elapsed, duration));
    const auto span = end->value - begin->value;
    if (!local || pass > (std::numeric_limits<std::int64_t>::max() - local->value) / span) return {};

    return project::Ticks { local->value + pass * span };
}

void MidiRecoveryCapture::drain()
{
    if (!origin_) return;

    auto read = fifo_.read(fifo_.getNumReady());
    read.forEach([&](int index) {
        const auto& packet = (*packets_)[static_cast<std::size_t>(index)];
        if (bytes_ + static_cast<std::size_t>(packet.size) > maximumCaptureBytes || messages_.getNumEvents() >= maximumCaptureEvents || !std::isfinite(packet.seconds)) { failed_.store(true); return; }
        if (cycle_ && packet.seconds < cycle_->getStart().inSeconds()) return;
        const auto ticks = recordingTick(packet.seconds);
        if (!ticks) { failed_.store(true); return; }
        const auto relative = std::max(0.0, static_cast<double>(ticks->value - origin_->value) * 960.0 / source_.project->ticksPerQuarter);
        messages_.addEvent(juce::MidiMessage(packet.bytes.data(), packet.size, relative)); bytes_ += static_cast<std::size_t>(packet.size);
    });
}

void MidiRecoveryCapture::drainRecent(double positionSeconds)
{
    const double cutoff = std::max(0.0, positionSeconds - retrospectiveWindowSeconds);
    while (!recent_.empty() && recent_.front().getTimeStamp() < cutoff) {
        bytes_ -= static_cast<std::size_t>(recent_.front().getRawDataSize());
        recent_.pop_front();
    }

    auto read = fifo_.read(fifo_.getNumReady());
    read.forEach([&](int index) {
        const auto& packet = (*packets_)[static_cast<std::size_t>(index)];
        if (!std::isfinite(packet.seconds)) {
            failed_.store(true);
            return;
        }
        if (packet.seconds < cutoff) return;

        const juce::MidiMessage message(packet.bytes.data(), packet.size, packet.seconds);
        if (message.getChannel() == 0 && !message.isSysEx()) return;

        if (recent_.size() >= maximumCaptureEvents || bytes_ + static_cast<std::size_t>(packet.size) > maximumCaptureBytes) {
            failed_.store(true);
            return;
        }

        recent_.push_back(message);
        bytes_ += static_cast<std::size_t>(packet.size);
    });
}

juce::MidiMessageSequence MidiRecoveryCapture::recentPerformance(double positionSeconds)
{
    drainRecent(positionSeconds);
    juce::MidiMessageSequence sequence;
    if (failed()) return sequence;

    const double cutoff = std::max(0.0, positionSeconds - retrospectiveWindowSeconds);
    for (auto message : recent_) {
        if (message.getTimeStamp() < cutoff) continue;
        if (message.getChannel() != 0) message.setChannel(1);
        sequence.addEvent(message);
    }
    sequence.updateMatchedPairs();

    const int events = sequence.getNumEvents();
    for (int index = 0; index < events; ++index) {
        const auto* event = sequence.getEventPointer(index);
        if (!event->message.isNoteOn() || event->noteOffObject != nullptr) continue;

        auto off = juce::MidiMessage::noteOff(1, event->message.getNoteNumber());
        off.setTimeStamp(std::max(positionSeconds, sequence.getEndTime()));
        sequence.addEvent(off);
    }
    sequence.updateMatchedPairs();
    return sequence;
}

storage::StoreResult<std::optional<MidiBackup>> MidiRecoveryCapture::snapshot()
{
    try {
        drain();
        if (!messages_.getNumEvents()) return std::optional<MidiBackup> {};
        juce::MidiFile file; file.setTicksPerQuarterNote(960); file.addTrack(messages_); juce::MemoryOutputStream output;
        if (!file.writeTo(output, 0) || output.getDataSize() > maximumCaptureBytes) return storage::StoreError { "midi_recovery_size", "진행 중 MIDI 복구 자료를 인코딩하지 못했습니다.", {} };
        const auto* begin = static_cast<const char*>(output.getData()); return std::optional<MidiBackup> { MidiBackup { id_, { begin, begin + output.getDataSize() } } };
    } catch (const std::exception& error) { return storage::StoreError { "midi_recovery_capture", error.what(), {} }; }
}
}
