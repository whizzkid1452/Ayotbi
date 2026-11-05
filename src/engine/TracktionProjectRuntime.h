#pragma once

#include "TracktionPluginStateSource.h"
#include "session/ProjectSession.h"

namespace ayotbi::engine {

using PluginRegistry = std::map<std::string, juce::PluginDescription>;

class TracktionProjectRuntime final : public session::ProjectRuntime {
public:
    TracktionProjectRuntime(tracktion::engine::Engine&, const project::ProjectSnapshot&,
        const storage::ProjectStore&, const PluginRegistry&);
    [[nodiscard]] storage::PluginSnapshotSource& pluginSnapshots() override;
    void stop() override;
    // Engine operations and diagnostics only; UI changes go through ProjectSession.
    [[nodiscard]] tracktion::engine::Edit& edit();

private:
    std::unique_ptr<tracktion::engine::Edit> edit_;
    TracktionPluginStateSource snapshots_;
};

}
