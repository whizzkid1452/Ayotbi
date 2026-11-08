#pragma once
#include <juce_core/juce_core.h>
#include <functional>

namespace ayotbi::plugins {
struct ChildResult {
    bool started = false;
    bool timedOut = false;
    bool stopped = false;
    bool cancelled = false;
    bool controlFailed = false;
    int exitCode = -1;
    int signal = 0;
};
ChildResult runChildProcess(const juce::StringArray&, int timeoutMs,
    const std::function<bool()>& cancelled = {}, const std::function<void()>& poll = {});
}
