#include "worker-process.h"
#include <chrono>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
extern char **environ;
namespace ayotbi::host {
WorkerProcess::WorkerProcess() = default;
WorkerProcess::~WorkerProcess() { stop(); }
juce::File workerExecutable() {
  const auto configured = juce::SystemStats::getEnvironmentVariable("AYOTBI_PLUGIN_WORKER_PATH", "");
  return configured.isNotEmpty() ? juce::File(configured) :
      juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory()
        .getSiblingFile("Helpers").getChildFile("Ayotbi Plugin Worker");
}
bool WorkerProcess::start(const juce::File &executable, const juce::String &mode, juce::String &error) {
  if (pid > 0 || !executable.existsAsFile()) { error = "PLUGIN_WORKER_UNAVAILABLE"; return false; }
  int sockets[2];
  if (::socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) != 0) { error = "PLUGIN_IPC_UNAVAILABLE"; return false; }
  socket = sockets[0]; configureSocket(socket); configureSocket(sockets[1]);
  ::fcntl(socket, F_SETFD, FD_CLOEXEC);
  char pattern[] = "/tmp/ayotbi-plugin-XXXXXX";
  memory = ::mkstemp(pattern);
  if (memory >= 0) { ::fchmod(memory, 0600); ::unlink(pattern); }
  if (memory < 0 || ::ftruncate(memory, sizeof(SharedAudio)) != 0) { ::close(sockets[1]); error = "PLUGIN_MEMORY_UNAVAILABLE"; stop(); return false; }
  const auto region = ::mmap(nullptr, sizeof(SharedAudio), PROT_READ | PROT_WRITE, MAP_SHARED, memory, 0);
  if (region == MAP_FAILED) { ::close(sockets[1]); error = "PLUGIN_MEMORY_UNAVAILABLE"; stop(); return false; }
  shared = new (region) SharedAudio();
  // 원본 fd와 목적 fd가 겹치지 않게 복제한다. 자식은 socket3/memory4만 받는다.
  const int childSocket = ::fcntl(sockets[1], F_DUPFD_CLOEXEC, 10);
  const int childMemory = ::fcntl(memory, F_DUPFD_CLOEXEC, 10);
  ::close(sockets[1]); ::fcntl(memory, F_SETFD, FD_CLOEXEC);
  if (childSocket < 0 || childMemory < 0) { if (childSocket >= 0) ::close(childSocket); if (childMemory >= 0) ::close(childMemory); error = "PLUGIN_IPC_UNAVAILABLE"; stop(); return false; }
  posix_spawn_file_actions_t actions; ::posix_spawn_file_actions_init(&actions);
  ::posix_spawn_file_actions_adddup2(&actions, childSocket, 3);
  ::posix_spawn_file_actions_adddup2(&actions, childMemory, 4);
  ::posix_spawn_file_actions_addclose(&actions, childSocket);
  ::posix_spawn_file_actions_addclose(&actions, childMemory);
  const auto path = executable.getFullPathName().toStdString(), argument = mode.toStdString();
  char *arguments[]{const_cast<char *>(path.c_str()), const_cast<char *>(argument.c_str()), nullptr};
  pid_t nextPid = -1;
  posix_spawnattr_t attributes; ::posix_spawnattr_init(&attributes);
#ifdef POSIX_SPAWN_CLOEXEC_DEFAULT
  ::posix_spawnattr_setflags(&attributes, POSIX_SPAWN_CLOEXEC_DEFAULT);
#endif
  const auto result = ::posix_spawn(&nextPid, path.c_str(), &actions, &attributes, arguments, environ);
  ::posix_spawnattr_destroy(&attributes);
  ::posix_spawn_file_actions_destroy(&actions); ::close(childSocket); ::close(childMemory);
  if (result != 0) { error = "PLUGIN_SPAWN_FAILED"; stop(); return false; }
  pid = static_cast<int>(nextPid); return true;
}
bool WorkerProcess::running() {
  if (pid <= 0) return false;
  int status = 0; const auto result = ::waitpid(pid, &status, WNOHANG);
  if (result == 0) return true;
  if (result == pid || (result < 0 && errno == ECHILD)) { pid = -1; if (shared) fail(*shared, Fault::Died); }
  return false;
}
bool WorkerProcess::request(const juce::var &input, juce::var &output, int timeoutMs) {
  const std::lock_guard<std::mutex> lock(control);
  if (!running()) return false;
  std::string response;
  const auto began = std::chrono::steady_clock::now();
  const auto written = writeFrame(socket, juce::JSON::toString(input, true).toStdString(), timeoutMs);
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
  const auto remaining = std::max(1, timeoutMs - static_cast<int>(elapsed));
  if (!written || elapsed >= timeoutMs || !readFrame(socket, response, remaining) ||
      juce::JSON::parse(juce::String::fromUTF8(response.data(), static_cast<int>(response.size())), output).failed() ||
      !output.isObject() || !output["ok"].isBool()) {
    const auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
    if (running()) fail(*shared, duration >= timeoutMs - 1 ? Fault::Deadline : Fault::Protocol);
    terminate(); return false;
  }
  return static_cast<bool>(output["ok"]);
}
void WorkerProcess::terminate() {
  if (socket >= 0) { ::shutdown(socket, SHUT_RDWR); ::close(socket); socket = -1; }
  if (pid > 0) {
    const auto previous = pid; pid = -1; ::kill(previous, SIGKILL);
    bool reaped = false;
    for (int attempt = 0; attempt < 50; ++attempt) {
      if (::waitpid(previous, nullptr, WNOHANG) != 0) { reaped = true; break; }
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (!reaped) std::thread([previous] { ::waitpid(previous, nullptr, 0); }).detach();
  }
}
void WorkerProcess::stop() {
  terminate();
  if (shared) { ::munmap(shared, sizeof(SharedAudio)); shared = nullptr; }
  if (memory >= 0) { ::close(memory); memory = -1; }
}
} // namespace ayotbi::host
