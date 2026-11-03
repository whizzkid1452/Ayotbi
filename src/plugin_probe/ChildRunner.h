#pragma once
#include <juce_core/juce_core.h>

namespace ayotbi::plugins {
struct ChildResult {
    bool started = false;
    bool timedOut = false;
    bool stopped = false;
    int exitCode = -1;
    int signal = 0;
};
ChildResult runChildProcess(const juce::StringArray&, int timeoutMs);
}
