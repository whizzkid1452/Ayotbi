#pragma once

#include "engine/TracktionProjectRuntime.h"
#include "project/RenderPlan.h"
#include <atomic>
#include <nlohmann/json.hpp>

namespace ayotbi::render {

inline constexpr int wavRenderPackageVersion = 2;
inline constexpr int multiFormatRenderPackageVersion = 3;
inline constexpr int mixingStemsRenderPackageVersion = 4;
inline constexpr int independentStemPackageVersion = 5;

struct VerifiedRender {
    project::Project source;
    project::RenderPlan plan;
    std::string sourceHash, listeningHash;
    std::optional<std::string> sourceDocumentHash;
    juce::File folder;
    [[nodiscard]] juce::File listeningFile() const;
};

[[nodiscard]] std::string canonicalProject(const project::Project&);
[[nodiscard]] std::string textHash(const std::string&);
[[nodiscard]] nlohmann::json settingsJson(const project::RenderSettings&);
[[nodiscard]] project::RenderSettings readSettings(const nlohmann::json&);
[[nodiscard]] std::string outputFileName(const project::RenderSettings&, std::size_t outputIndex);
[[nodiscard]] std::unique_ptr<juce::AudioFormat> outputFormat(project::RenderFormat);
[[nodiscard]] nlohmann::json inspectAudio(const juce::File&, const project::RenderPlan&, const std::function<bool()>& cancelled = {});
[[nodiscard]] VerifiedRender verifyPackage(const juce::File&, const std::function<bool()>& cancelled = {});
[[nodiscard]] storage::StoreResult<std::string> importForListening(const VerifiedRender&, storage::ProjectStore&,
    const std::function<bool()>& cancelled = {});
[[nodiscard]] project::Project playbackModel(const VerifiedRender&, const std::string& assetHash);
[[nodiscard]] juce::File companionRenderer();
void writeRenderProgress(const juce::File& folder, double value);
[[nodiscard]] storage::StoreResult<VerifiedRender> exportProject(const juce::File& projectFolder,
    const std::string& expectedDocumentHash, const engine::PluginRegistry&, const project::RenderSettings&,
    const juce::File& destinationParent, const std::function<bool()>& cancelled, std::atomic<float>& progress);

}
