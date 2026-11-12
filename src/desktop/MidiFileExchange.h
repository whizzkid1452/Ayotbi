#pragma once

#include "project/Editor.h"
#include "storage/ProjectStore.h"

#include <juce_audio_basics/juce_audio_basics.h>

namespace ayotbi::desktop {

struct MidiFileImport {
    project::Apply edit;
    std::size_t trackCount = 0;
    std::size_t skipped = 0;
};

[[nodiscard]] storage::StoreResult<MidiFileImport> readMidiFile(
    const juce::File&, const project::Project&, project::Ticks start);
[[nodiscard]] storage::StoreResult<std::size_t> writeMidiFile(
    const juce::File&, const project::Project&, int format);

}
