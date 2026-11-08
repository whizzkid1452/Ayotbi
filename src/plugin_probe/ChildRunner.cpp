#include "ChildRunner.h"
#include <chrono>

#if !JUCE_WINDOWS
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <thread>
#include <vector>
#if JUCE_MAC
#include <crt_externs.h>
#else
extern char** environ;
#endif
#endif

namespace ayotbi::plugins {
ChildResult runChildProcess(const juce::StringArray& arguments, int timeoutMs,
    const std::function<bool()>& cancelled, const std::function<void()>& poll)
{
    ChildResult result;
    const auto shouldStop = [&] {
        try {
            if (cancelled && cancelled()) { result.cancelled = true; return true; }
            if (poll) poll();
        } catch (...) { result.controlFailed = true; return true; }
        return false;
    };
#if JUCE_WINDOWS
    juce::ChildProcess process;
    result.started = process.start(arguments, 0);
    if (!result.started) return result;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (!process.waitForProcessToFinish(10)) {
        const bool requested = shouldStop();
        if (requested || std::chrono::steady_clock::now() >= deadline) {
            result.timedOut = !requested;
            process.kill();
            result.stopped = process.waitForProcessToFinish(2000);
            return result;
        }
    }
    result.stopped = true;
    result.exitCode = static_cast<int>(process.getExitCode());
#else
    if (arguments.isEmpty()) return result;
    std::vector<std::string> strings;
    for (const auto& argument : arguments) strings.push_back(argument.toStdString());
    std::vector<char*> argv;
    for (auto& string : strings) argv.push_back(string.data());
    argv.push_back(nullptr);
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions) != 0) return result;
    const auto stdoutStatus = posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
    const auto stderrStatus = posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    if (stdoutStatus != 0 || stderrStatus != 0) { posix_spawn_file_actions_destroy(&actions); return result; }
    pid_t pid = 0;
#if JUCE_MAC
    auto** environment = *_NSGetEnviron();
#else
    auto** environment = environ;
#endif
    const auto status = posix_spawn(&pid, argv[0], &actions, nullptr, argv.data(), environment);
    posix_spawn_file_actions_destroy(&actions);
    if (status != 0) return result;
    result.started = true;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    for (;;) {
        int state = 0;
        const auto waited = waitpid(pid, &state, WNOHANG);
        if (waited == pid) {
            result.stopped = true;
            if (WIFEXITED(state)) result.exitCode = WEXITSTATUS(state);
            if (WIFSIGNALED(state)) result.signal = WTERMSIG(state);
            return result;
        }
        if (waited < 0 && errno != EINTR) return result;
        const bool stopping = result.timedOut || result.cancelled || result.controlFailed;
        const bool requested = !stopping && shouldStop();
        if (requested || std::chrono::steady_clock::now() >= deadline) {
            if (stopping) return result;
            result.timedOut = !requested;
            if (::kill(pid, SIGKILL) != 0 && errno != ESRCH) return result;
            deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
#endif
    return result;
}
}
