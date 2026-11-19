#pragma once

#include "SnapshotSave.h"

namespace ayotbi::storage {

[[nodiscard]] StoreResult<std::monostate> writePluginPreset(const std::filesystem::path&, const CapturedPluginState&);
[[nodiscard]] StoreResult<CapturedPluginState> readPluginPreset(const std::filesystem::path&);

}
