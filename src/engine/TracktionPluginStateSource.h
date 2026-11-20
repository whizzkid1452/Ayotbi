#pragma once

#include "storage/SnapshotSave.h"
#include <tracktion_engine/tracktion_engine.h>

namespace ayotbi::engine {

// Conservative policy until a plugin's capture-while-playing support is verified.
class TracktionPluginStateSource final : public storage::PluginSnapshotSource {
public:
    explicit TracktionPluginStateSource(tracktion::engine::Edit&, bool captureAllowed = true,
        std::set<project::Id> preservedPlugins = {});
    [[nodiscard]] storage::SnapshotRuntime runtime() const override;
    [[nodiscard]] storage::PluginSavePolicy savePolicy(const project::Id&) const override;
    [[nodiscard]] storage::StoreResult<storage::CapturedPluginState> capture(const project::Id&) override;

private:
    tracktion::engine::Edit& edit_;
    bool captureAllowed_ = true;
    std::set<project::Id> preservedPlugins_;
};

}
