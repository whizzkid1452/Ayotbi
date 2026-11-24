#pragma once

#include "TracktionPluginStateSource.h"
#include "session/ProjectSession.h"
#include "LevelTap.h"
#include "RoutingRuntime.h"

namespace ayotbi::engine {

class PreparedWarpAudio;

using PluginRegistry = std::map<std::string, juce::PluginDescription>;

class TracktionProjectRuntime final : public session::ProjectRuntime {
public:
    TracktionProjectRuntime(tracktion::engine::Engine&, const project::ProjectSnapshot&,
        const storage::ProjectStore&, const PluginRegistry&, const std::optional<project::Project>& renderedPlayback = {},
        std::optional<double> renderSourceEnd = {}, std::set<project::Id> missingInstances = {});
    [[nodiscard]] storage::PluginSnapshotSource& pluginSnapshots() override;
    void stop() override;
    [[nodiscard]] const std::set<project::Id>& missingInstances() const { return missingInstances_; }
    [[nodiscard]] storage::StoreResult<std::unique_ptr<session::PreparedRuntimeUpdate>> prepareUpdate(const project::ProjectSnapshot&) override;
    [[nodiscard]] MeterLevel readLevels(const project::Id& trackId);
    // Engine operations and diagnostics only; UI changes go through ProjectSession.
    [[nodiscard]] tracktion::engine::Edit& edit();

private:
    class ControlsUpdate;
    project::ProjectSnapshot source_;
    project::RoutingAudibility audibility_;
    std::vector<std::shared_ptr<PreparedWarpAudio>> warpSources_;
    std::unique_ptr<tracktion::engine::Edit> edit_;
    TracktionPluginStateSource snapshots_;
    std::map<project::Id, std::unique_ptr<LevelTap>> meters_;
    LevelTap masterMeter_;
    bool renderedPlayback_ = false;
    std::set<project::Id> missingInstances_;
};

}
