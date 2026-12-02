#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ayotbi::process {

using Environment = std::map<std::string, std::string>;
[[nodiscard]] Environment currentEnvironment();

struct Command {
    std::vector<std::string> arguments;
    std::filesystem::path workingDirectory;
    Environment environment;
    int timeoutMs = 60000;
    std::size_t outputLimitBytes = 4 * 1024 * 1024;
    std::function<bool()> cancelled;
    std::optional<std::filesystem::path> inputFile;
};

struct CommandResult {
    bool started = false, stopped = false, timedOut = false, cancelled = false, outputLimited = false, controlFailed = false;
    int exitCode = -1, signal = 0;
    std::string output, error, startError;
    [[nodiscard]] bool succeeded() const
    { return started && stopped && exitCode == 0 && signal == 0 && !timedOut && !cancelled && !outputLimited && !controlFailed; }
};

// A blocking worker-thread boundary. Arguments are never evaluated by a shell.
// Timeout/cancellation terminate the owned process group (Windows: Job Object).
[[nodiscard]] CommandResult run(const Command&);
[[nodiscard]] CommandResult run(const Command&, const std::function<void(std::string_view)>& observeStderr);

}
