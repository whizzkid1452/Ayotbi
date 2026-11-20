#pragma once

#include "project/PunchEdit.h"
#include "storage/ProjectStore.h"
#include <juce_audio_formats/juce_audio_formats.h>

namespace ayotbi::engine { struct RecordedAudioTake; }

namespace ayotbi::desktop {

struct ImportedAudio {
    std::string hash;
    project::AudioAsset asset;
    std::string name;
};

// Blocking worker operation. Decode in fixed blocks, retain the original sample
// rate, and publish only a completed PCM WAV to the content store.
[[nodiscard]] storage::StoreResult<ImportedAudio> importAudio(
    const juce::File& source, const juce::File& scratchFolder,
    storage::ProjectStore&, const std::function<bool()>& cancelled = {});

// Repairs only the PCM24 RIFF WAV shape written by the recorder. The original
// interrupted file is never modified; incomplete final frames are excluded.
[[nodiscard]] storage::StoreResult<ImportedAudio> recoverAudioRecording(
    const juce::File& source, const juce::File& scratchFolder,
    storage::ProjectStore&, const std::function<bool()>& cancelled = {});

struct CycleCapture {
    project::PunchRange range;
    project::Id group;
};

struct AudioCaptureOptions {
    std::optional<project::PunchRange> punch;
    std::optional<CycleCapture> cycle;
};

struct RecordedTakeSelection {
    project::Id track, take;
    std::optional<project::Id> group;
};

struct ImportedRecording {
    project::Apply edit;
    std::vector<RecordedTakeSelection> selections;
};

[[nodiscard]] storage::StoreResult<ImportedRecording> importRecordingTakes(
    const std::vector<engine::RecordedAudioTake>&, const project::ProjectSnapshot&,
    const juce::File& scratchFolder, storage::ProjectStore&, const std::function<bool()>& cancelled = {},
    const AudioCaptureOptions& = {});

}
