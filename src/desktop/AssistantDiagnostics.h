#pragma once

#include "control/ControlWire.h"

#include <chrono>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace ayotbi::desktop {

class AssistantDiagnostics;
using AssistantClock = std::chrono::steady_clock;

class AssistantTrace {
public:
    explicit AssistantTrace(const control::Json& request);

    void record(const char* stage, const char* phase, std::string_view outcome = {}, std::string_view reason = {},
        std::optional<AssistantClock::time_point> started = {}, std::string_view resultKind = {}) const noexcept;
    void receive(std::string_view line) const noexcept;
    [[nodiscard]] AssistantTrace withTask(const control::Json& response) const;

private:
    void enqueue(control::Json event, const char* component) const;

    std::shared_ptr<AssistantDiagnostics> diagnostics_;
    std::string traceId_, workerSpanId_, uiSpanId_, taskId_, action_;
};

struct AssistantDiagnosticTask {
    std::string id, action, outcome, resultKind;
    juce::Time time;
};

[[nodiscard]] juce::File assistantDiagnosticsDirectory();
[[nodiscard]] std::vector<AssistantDiagnosticTask> recentAssistantDiagnosticTasks();
[[nodiscard]] bool exportAssistantDiagnostics(std::string_view task, const juce::File& destination);

}
