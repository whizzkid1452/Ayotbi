#include "Command.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cwchar>
#include <stdexcept>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <crt_externs.h>
#else
extern char** environ;
#endif
#endif

namespace ayotbi::process {
namespace {
using Clock = std::chrono::steady_clock;
bool requestStop(const Command& command, CommandResult& result)
{
    try { if (command.cancelled && command.cancelled()) result.cancelled = true; }
    catch (...) { result.controlFailed = true; }
    return result.cancelled || result.controlFailed || result.outputLimited;
}
void append(const Command& command, CommandResult& result, std::string& target, const char* bytes, std::size_t count,
    const std::function<void(std::string_view)>& observeStderr)
{
    const auto available = command.outputLimitBytes - result.output.size() - result.error.size();
    const auto accepted = std::min(count, available);
    target.append(bytes, accepted);
    if (&target == &result.error && observeStderr && accepted != 0) {
        try { observeStderr({ bytes, accepted }); }
        catch (...) {} // Observation must not change the subprocess result.
    }
    if (count > available) result.outputLimited = true;
}
#ifdef _WIN32
struct Handle {
    HANDLE value = nullptr;
    ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
};
std::wstring wide(const std::string& text)
{
    if (text.empty()) return {};
    const auto length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (length == 0) throw std::invalid_argument("Invalid UTF-8 process argument");
    std::wstring result(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), result.data(), length); return result;
}
std::string utf8(const std::wstring& text)
{
    if (text.empty()) return {};
    const auto length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (length == 0) throw std::invalid_argument("Invalid Unicode process environment");
    std::string result(static_cast<std::size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), result.data(), length, nullptr, nullptr); return result;
}
std::wstring quote(const std::wstring& text)
{
    std::wstring result = L"\""; std::size_t slashes = 0;
    for (const auto ch : text) {
        if (ch == L'\\') { ++slashes; continue; }
        if (ch == L'"') { result.append(slashes * 2 + 1, L'\\'); result += ch; }
        else { result.append(slashes, L'\\'); result += ch; }
        slashes = 0;
    }
    result.append(slashes * 2, L'\\'); return result + L'"';
}
#else
struct Descriptor {
    int value = -1;
    ~Descriptor() { if (value >= 0) ::close(value); }
    void close() { if (value >= 0) { ::close(value); value = -1; } }
};
#endif
}

Environment currentEnvironment()
{
    Environment result;
#ifdef _WIN32
    auto* block = GetEnvironmentStringsW();
    if (!block) throw std::runtime_error("Cannot read process environment");
    for (auto* entry = block; *entry; entry += std::wcslen(entry) + 1) {
        const std::wstring value(entry); const auto split = value.find(L'=', 1);
        if (split != std::wstring::npos && value.front() != L'=') result.emplace(utf8(value.substr(0, split)), utf8(value.substr(split + 1)));
    }
    FreeEnvironmentStringsW(block);
#else
#ifdef __APPLE__
    auto** entries = *_NSGetEnviron();
#else
    auto** entries = environ;
#endif
    for (auto** entry = entries; entry && *entry; ++entry) {
        const std::string value(*entry); const auto split = value.find('=');
        if (split != std::string::npos) result.emplace(value.substr(0, split), value.substr(split + 1));
    }
#endif
    return result;
}

CommandResult run(const Command& command)
{
    return run(command, {});
}

CommandResult run(const Command& command, const std::function<void(std::string_view)>& observeStderr)
{
    if (command.arguments.empty() || command.timeoutMs <= 0 || command.outputLimitBytes == 0
        || command.outputLimitBytes > 64 * 1024 * 1024 || !std::filesystem::is_directory(command.workingDirectory))
        throw std::invalid_argument("Invalid process command or working directory");
    if (command.inputFile && (!command.inputFile->is_absolute() || !std::filesystem::is_regular_file(*command.inputFile)))
        throw std::invalid_argument("Process input must be an absolute regular file");
    for (const auto& argument : command.arguments) if (argument.find('\0') != std::string::npos) throw std::invalid_argument("Process arguments cannot contain NUL");
    for (const auto& [key, value] : command.environment)
        if (key.empty() || key.find_first_of("=\0", 0, 2) != std::string::npos || value.find('\0') != std::string::npos)
            throw std::invalid_argument("Invalid process environment entry");
    CommandResult result;
    if (requestStop(command, result)) return result;
    auto deadline = Clock::now() + std::chrono::milliseconds(command.timeoutMs);
#ifdef _WIN32
    SECURITY_ATTRIBUTES security { sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE };
    Handle outputRead, outputWrite, errorRead, errorWrite;
    constexpr DWORD pipeBufferBytes = 64 * 1024;
    if (!CreatePipe(&outputRead.value, &outputWrite.value, &security, pipeBufferBytes)
        || !CreatePipe(&errorRead.value, &errorWrite.value, &security, pipeBufferBytes)
        || !SetHandleInformation(outputRead.value, HANDLE_FLAG_INHERIT, 0) || !SetHandleInformation(errorRead.value, HANDLE_FLAG_INHERIT, 0))
    { result.startError = "Cannot create process pipes"; return result; }
    const auto* inputPath = command.inputFile ? command.inputFile->c_str() : L"NUL";
    Handle input; input.value = CreateFileW(inputPath, GENERIC_READ, FILE_SHARE_READ, &security, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (input.value == INVALID_HANDLE_VALUE) { result.startError = "Cannot open process input"; return result; }
    Handle job; job.value = CreateJobObjectW(nullptr, nullptr); JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits {};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job.value || !SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
    { result.startError = "Cannot create process job"; return result; }
    std::wstring line;
    for (const auto& argument : command.arguments) { if (!line.empty()) line += L' '; line += quote(wide(argument)); }
    std::vector<std::pair<std::wstring, std::wstring>> entries;
    for (const auto& [key, value] : command.environment) entries.emplace_back(wide(key), wide(value));
    const auto compare = [](const auto& left, const auto& right) {
        return CompareStringOrdinal(left.first.data(), static_cast<int>(left.first.size()), right.first.data(), static_cast<int>(right.first.size()), TRUE);
    };
    std::sort(entries.begin(), entries.end(), [&](const auto& left, const auto& right) { return compare(left, right) == CSTR_LESS_THAN; });
    std::wstring environment;
    for (std::size_t index = 0; index < entries.size(); ++index) {
        if (index && compare(entries[index - 1], entries[index]) == CSTR_EQUAL) throw std::invalid_argument("Duplicate Windows environment key");
        environment += entries[index].first + L'=' + entries[index].second; environment += L'\0';
    }
    environment += L'\0';
    STARTUPINFOW startup {}; startup.cb = sizeof(startup); startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = input.value; startup.hStdOutput = outputWrite.value; startup.hStdError = errorWrite.value;
    PROCESS_INFORMATION process {};
    if (!CreateProcessW(wide(command.arguments.front()).c_str(), line.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT, environment.data(), command.workingDirectory.c_str(), &startup, &process))
    { result.startError = "Cannot start executable: " + std::to_string(GetLastError()); return result; }
    Handle processHandle, threadHandle; processHandle.value = process.hProcess; threadHandle.value = process.hThread;
    if (!AssignProcessToJobObject(job.value, processHandle.value)) {
        TerminateProcess(processHandle.value, 1); WaitForSingleObject(processHandle.value, 2000);
        result.startError = "Cannot isolate process job"; return result;
    }
    result.started = true;
    if (ResumeThread(threadHandle.value) == static_cast<DWORD>(-1)) {
        result.controlFailed = true; TerminateJobObject(job.value, 1);
        result.stopped = WaitForSingleObject(processHandle.value, 2000) == WAIT_OBJECT_0; return result;
    }
    CloseHandle(outputWrite.value); outputWrite.value = nullptr; CloseHandle(errorWrite.value); errorWrite.value = nullptr;
    const auto drain = [&](HANDLE pipe, std::string& target) {
        std::array<char, pipeBufferBytes> bytes; DWORD available = 0, count = 0;
        if (PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr) && available
            && ReadFile(pipe, bytes.data(), std::min<DWORD>(available, static_cast<DWORD>(bytes.size())), &count, nullptr))
            append(command, result, target, bytes.data(), count, observeStderr);
        return count > 0;
    };
    for (;;) {
        const auto readOutput = drain(outputRead.value, result.output);
        const auto readError = drain(errorRead.value, result.error);
        const auto waited = WaitForSingleObject(processHandle.value, readOutput || readError ? 0 : 10);
        if (waited == WAIT_FAILED) result.controlFailed = true;
        if (waited == WAIT_OBJECT_0) {
            for (;;) {
                const auto size = result.output.size() + result.error.size(); drain(outputRead.value, result.output); drain(errorRead.value, result.error);
                if (result.outputLimited || size == result.output.size() + result.error.size()) break;
            }
            DWORD code = 0; GetExitCodeProcess(processHandle.value, &code); result.exitCode = static_cast<int>(code); result.stopped = true; return result;
        }
        const bool requested = requestStop(command, result);
        if (requested || Clock::now() >= deadline) {
            result.timedOut = !requested; TerminateJobObject(job.value, 1);
            result.stopped = WaitForSingleObject(processHandle.value, 2000) == WAIT_OBJECT_0; return result;
        }
    }
#else
    int outputPipe[2], errorPipe[2];
    if (::pipe(outputPipe) != 0) { result.startError = std::generic_category().message(errno); return result; }
    Descriptor outputRead { outputPipe[0] }, outputWrite { outputPipe[1] };
    if (::pipe(errorPipe) != 0) { result.startError = std::generic_category().message(errno); return result; }
    Descriptor errorRead { errorPipe[0] }, errorWrite { errorPipe[1] };
    for (const auto fd : { outputRead.value, errorRead.value }) {
        if (fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK) != 0) { result.startError = "Cannot configure process pipes"; return result; }
    }
    for (const auto fd : { outputRead.value, outputWrite.value, errorRead.value, errorWrite.value }) fcntl(fd, F_SETFD, FD_CLOEXEC);
    std::vector<std::string> arguments = command.arguments, environment;
    std::vector<char*> argv, envp;
    for (auto& argument : arguments) argv.push_back(argument.data());
    argv.push_back(nullptr);
    for (const auto& [key, value] : command.environment) environment.push_back(key + '=' + value);
    for (auto& entry : environment) envp.push_back(entry.data());
    envp.push_back(nullptr);
    posix_spawn_file_actions_t actions; posix_spawnattr_t attributes;
    if (posix_spawn_file_actions_init(&actions) != 0) { result.startError = "Cannot initialise process actions"; return result; }
    if (posix_spawnattr_init(&attributes) != 0) { posix_spawn_file_actions_destroy(&actions); result.startError = "Cannot initialise process attributes"; return result; }
    int status = posix_spawn_file_actions_addchdir_np(&actions, command.workingDirectory.c_str());
    const auto* inputPath = command.inputFile ? command.inputFile->c_str() : "/dev/null";
    if (status == 0) status = posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, inputPath, O_RDONLY, 0);
    if (status == 0) status = posix_spawn_file_actions_adddup2(&actions, outputWrite.value, STDOUT_FILENO);
    if (status == 0) status = posix_spawn_file_actions_adddup2(&actions, errorWrite.value, STDERR_FILENO);
    if (status == 0) status = posix_spawnattr_setpgroup(&attributes, 0);
    if (status == 0) status = posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
    pid_t pid = 0;
    if (status == 0) status = posix_spawn(&pid, argv[0], &actions, &attributes, argv.data(), envp.data());
    posix_spawn_file_actions_destroy(&actions); posix_spawnattr_destroy(&attributes);
    if (status != 0) { result.startError = std::generic_category().message(status); return result; }
    result.started = true; outputWrite.close(); errorWrite.close(); bool stopping = false;
    const auto drain = [&](Descriptor& descriptor, std::string& target) {
        if (descriptor.value < 0) return;
        std::array<char, 65536> bytes; const auto count = ::read(descriptor.value, bytes.data(), bytes.size());
        if (count > 0) append(command, result, target, bytes.data(), static_cast<std::size_t>(count), observeStderr);
        else if (count == 0) descriptor.close();
        else if (errno != EAGAIN && errno != EINTR) { result.controlFailed = true; descriptor.close(); }
    };
    for (;;) {
        drain(outputRead, result.output); drain(errorRead, result.error);
        int state = 0; const auto waited = waitpid(pid, &state, WNOHANG);
        if (waited == pid) {
            while (!result.outputLimited && (outputRead.value >= 0 || errorRead.value >= 0)) {
                const auto size = result.output.size() + result.error.size(); drain(outputRead, result.output); drain(errorRead, result.error);
                if (size == result.output.size() + result.error.size()) break;
            }
            result.stopped = true;
            if (WIFEXITED(state)) result.exitCode = WEXITSTATUS(state);
            if (WIFSIGNALED(state)) result.signal = WTERMSIG(state);
            return result;
        }
        if (waited < 0 && errno != EINTR) { result.controlFailed = true; return result; }
        const bool requested = !stopping && requestStop(command, result);
        if (requested || Clock::now() >= deadline) {
            if (stopping) return result;
            result.timedOut = !requested; stopping = true;
            if (::kill(-pid, SIGKILL) != 0 && errno != ESRCH) return result;
            deadline = Clock::now() + std::chrono::seconds(2);
        }
        pollfd pipes[] { { outputRead.value, POLLIN, 0 }, { errorRead.value, POLLIN, 0 } };
        if (::poll(pipes, 2, 10) < 0 && errno != EINTR) { result.controlFailed = true; }
    }
#endif
}

}
