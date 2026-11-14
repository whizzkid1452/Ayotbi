#pragma once

#include "DesktopController.h"

namespace ayotbi::desktop {

[[nodiscard]] std::string githubCredential(const std::function<bool()>& cancelled);
[[nodiscard]] std::unique_ptr<juce::Component> createGitHubReviewsPanel(DesktopController&);

}
