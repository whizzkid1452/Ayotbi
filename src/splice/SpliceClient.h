#pragma once

#include <atomic>
#include <functional>
#include <stdexcept>
#include <vector>
#include <juce_core/juce_core.h>

namespace ayotbi::splice {

struct Error final : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct Sample {
    juce::String id, name, details, pageUrl;
};

bool hasAccount();
void connect(const std::atomic_bool& cancelled, const std::function<void(juce::URL)>& authorize);
void disconnect();
[[nodiscard]] std::vector<Sample> search(const juce::String& query);
[[nodiscard]] juce::File download(const Sample& sample);
[[nodiscard]] std::vector<Sample> similar(const Sample& sample);
[[nodiscard]] bool isSplicePage(const juce::String& url);

}
