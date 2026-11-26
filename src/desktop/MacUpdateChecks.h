#pragma once

#include <functional>

namespace ayotbi::desktop {

[[nodiscard]] std::function<bool()> startMacUpdateChecks();

}
