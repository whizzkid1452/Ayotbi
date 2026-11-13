#pragma once

#include "engine/TracktionProjectRuntime.h"
#include "project/RenderPlan.h"
#include <atomic>
#include <nlohmann/json.hpp>

namespace ayotbi::render {

inline constexpr int currentRenderPackageVersion = 2;

struct VerifiedRender {
    project::Project source;
    project::RenderPlan plan;
    std::string sourceHash, mixHash;
    std::optional<std::string> sourceDocumentHash;
    juce::File folder;
};

[[nodiscard]] std::string canonicalProject(const project::Project&);
[[nodiscard]] std::string textHash(const std::string&);
[[nodiscard]] nlohmann::json settingsJson(const project::RenderSettings&);
[[nodiscard]] project::RenderSettings readSettings(const nlohmann::json&);
[[nodiscard]] nlohmann::json inspectWav(const juce::File&, const project::RenderPlan&, const std::function<bool()>& cancelled = {});
[[nodiscard]] VerifiedRender verifyPackage(const juce::File&, const std::function<bool()>& cancelled = {});
[[nodiscard]] project::Project playbackModel(const VerifiedRender&);
[[nodiscard]] juce::File companionRenderer();
void writeRenderProgress(const juce::File& folder, double value);
[[nodiscard]] storage::StoreResult<VerifiedRender> exportProject(const juce::File& projectFolder,
    const std::string& expectedDocumentHash, const engine::PluginRegistry&, const project::RenderSettings&,
    const juce::File& destinationParent, const std::function<bool()>& cancelled, std::atomic<float>& progress);

}
