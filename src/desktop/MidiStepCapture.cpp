#include "MidiStepCapture.h"

#include <algorithm>

namespace ayotbi::desktop {

void MidiStepCapture::push(const juce::MidiMessage& midi)
{
    Event event {};
    if (midi.isNoteOnOrOff()) {
        event = { midi.isNoteOn() ? Kind::noteOn : Kind::noteOff, static_cast<std::uint8_t>(midi.getChannel() - 1),
            static_cast<std::uint8_t>(midi.getNoteNumber()), midi.getVelocity() };
    } else if (midi.isAllNotesOff() || midi.isAllSoundOff()) {
        event.kind = Kind::reset;
    } else {
        return;
    }

    const auto write = queue_.write(1);
    if (write.blockSize1 + write.blockSize2 == 0) {
        dropped_.store(true);
        return;
    }

    events_[static_cast<std::size_t>(write.blockSize1 != 0 ? write.startIndex1 : write.startIndex2)] = event;
}

void MidiStepCapture::resetChord()
{
    for (auto& channel : held_) channel.fill(false);
    velocities_.fill(0);
    heldCount_ = 0;
}

void MidiStepCapture::discard()
{
    dropped_.store(false);
    const auto read = queue_.read(queue_.getNumReady());
    resetChord();
}

bool MidiStepCapture::readChords(const std::function<void(std::span<const MidiStepNote>)>& commit)
{
    if (dropped_.exchange(false)) {
        discard();
        return false;
    }

    const auto read = queue_.read(queue_.getNumReady());
    read.forEach([&](int index) {
        const auto event = events_[static_cast<std::size_t>(index)];
        if (event.kind == Kind::reset) {
            resetChord();
            return;
        }

        auto& held = held_[event.channel][event.pitch];
        if (event.kind == Kind::noteOn) {
            if (!held) {
                held = true;
                ++heldCount_;
            }
            velocities_[event.pitch] = std::max(velocities_[event.pitch], static_cast<int>(event.velocity));
            return;
        }

        if (!held) return;
        held = false;
        if (--heldCount_ != 0) return;

        std::array<MidiStepNote, 128> notes {};
        std::size_t count = 0;
        for (int pitch = 0; pitch < static_cast<int>(velocities_.size()); ++pitch) {
            const auto velocity = velocities_[static_cast<std::size_t>(pitch)];
            if (velocity != 0) notes[count++] = { pitch, velocity };
        }
        resetChord();
        if (count != 0) commit(std::span(notes).first(count));
    });
    return true;
}

}
