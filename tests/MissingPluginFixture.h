#pragma once

#include "storage/JuceFilePath.h"
#include "storage/ProjectStore.h"

namespace ayotbi::desktop::testing {

inline storage::StoredProject saveMissingPluginSong(const juce::File& folder)
{
    storage::ProjectStore store(storage::filePath(folder));
    constexpr std::string_view originalState = "Original processor state";
    auto state = store.importPluginState(std::span<const char>(originalState));
    if (const auto* error = std::get_if<storage::StoreError>(&state)) throw std::runtime_error(error->message);

    project::Project song;
    song.id = "shared-session";
    song.name = "보컬 세션";
    song.schemaVersion = project::sidechainProjectSchema;
    song.trackOrder = { "vocal", "return", "keys" };
    song.tracks["vocal"].name = "리드 보컬";
    song.tracks["return"].name = "보컬 버스";
    song.tracks["return"].kind = project::TrackKind::bus;
    song.tracks["keys"].name = "건반";
    auto& compressor = song.plugins["voice-compressor"];
    compressor.identifier = "VST3:Studio:VoiceComp:9801";
    compressor.stateHash = std::get<std::string>(std::move(state));
    compressor.parameters = { { "threshold", 0.35 } };
    compressor.parameterOverrides = { { "threshold", 0.65 } };
    song.tracks.at("vocal").pluginChain = { "voice-compressor" };
    song.routes["vocal-bus"] = { "vocal", "return" };
    song.routes["return-out"] = { "return" };
    song.routes["keys-out"] = { "keys" };
    auto& threshold = song.automation["threshold-lane"];
    threshold.target = project::AutomationTarget::pluginParameter;
    threshold.targetId = "voice-compressor";
    threshold.parameterId = "threshold";
    threshold.points["first-point"] = { {}, 0.4 };

    const auto saved = store.save({ std::make_shared<const project::Project>(song), "original", 0 }, {});
    if (const auto* error = std::get_if<storage::StoreError>(&saved)) throw std::runtime_error(error->code + ": " + error->message);
    return { std::move(song), std::get<storage::SaveResult>(saved).documentHash };
}

}
