#pragma once

#include "project/Project.h"

#include <functional>

namespace ayotbi::desktop {

struct TrackSelection {
    std::function<project::Id()> current;
    std::function<void(project::Id)> select;

    [[nodiscard]] project::Id track() const { return current ? current() : project::Id {}; }
};

}
