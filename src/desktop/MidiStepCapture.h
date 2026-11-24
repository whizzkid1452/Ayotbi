#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <span>

namespace ayotbi::desktop {

struct MidiStepNote { int pitch, velocity; };

class MidiStepCapture {
public:
    void push(const juce::MidiMessage&);
    void discard();
    [[nodiscard]] bool readChords(const std::function<void(std::span<const MidiStepNote>)>&);

private:
    enum class Kind : std::uint8_t { noteOn, noteOff, reset };
    struct Event { Kind kind; std::uint8_t channel, pitch, velocity; };

    void resetChord();
    static constexpr int capacity = 512;
    std::array<Event, capacity> events_ {};
    juce::AbstractFifo queue_ { capacity };
    std::atomic_bool dropped_ { false };
    std::array<std::array<bool, 128>, 16> held_ {};
    std::array<int, 128> velocities_ {};
    int heldCount_ = 0;
};

}
