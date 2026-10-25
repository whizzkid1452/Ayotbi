#include "host-ipc.h"
#include <chrono>
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace ayotbi::host {
namespace {
using Clock = std::chrono::steady_clock;
bool transfer(int fd, void *buffer, std::size_t length, bool writing, Clock::time_point deadline) {
  auto *bytes = static_cast<char *>(buffer);
  while (length) {
    const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
    if (remaining <= 0) return false;
    pollfd wait{fd, static_cast<short>(writing ? POLLOUT : POLLIN), 0};
    const auto ready = ::poll(&wait, 1, static_cast<int>(remaining));
    if (ready < 0 && errno == EINTR) continue;
    if (ready <= 0 || (wait.revents & (POLLERR | POLLNVAL))) return false;
    const auto count = writing ? ::send(fd, bytes, length, 0) : ::recv(fd, bytes, length, 0);
    if (count < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) continue;
    if (count <= 0) return false;
    bytes += count; length -= static_cast<std::size_t>(count);
  }
  return true;
}
struct Header { std::uint32_t signature, protocol, length; };
}
void configureSocket(int fd) {
  ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
#ifdef SO_NOSIGPIPE
  int enabled = 1; ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled));
#endif
}
void fail(SharedAudio &shared, Fault fault) {
  std::uint32_t empty = 0;
  shared.fault.compare_exchange_strong(empty, static_cast<std::uint32_t>(fault));
}
bool writeFrame(int fd, const std::string &message, int timeoutMs) {
  if (message.empty() || message.size() > maximumMessageBytes) return false;
  Header header{magic, version, static_cast<std::uint32_t>(message.size())};
  const auto deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
  return transfer(fd, &header, sizeof(header), true, deadline) &&
         transfer(fd, const_cast<char *>(message.data()), message.size(), true, deadline);
}
bool readFrame(int fd, std::string &message, int timeoutMs) {
  const auto deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
  Header header{};
  if (!transfer(fd, &header, sizeof(header), false, deadline) || header.signature != magic ||
      header.protocol != version || header.length == 0 || header.length > maximumMessageBytes) return false;
  message.resize(header.length);
  return transfer(fd, message.data(), message.size(), false, deadline) && boundedJsonDepth(message);
}
bool boundedJsonDepth(const std::string &message) {
  int depth = 0; std::array<char, 64> stack{}; bool quoted = false, escaped = false;
  for (const auto character : message) {
    if (quoted) { if (escaped) escaped = false; else if (character == '\\') escaped = true; else if (character == '"') quoted = false; }
    else if (character == '"') quoted = true;
    else if (character == '{' || character == '[') { if (depth >= 64) return false; stack[depth++] = character; }
    else if (character == '}' || character == ']') { if (depth == 0 || stack[--depth] != (character == '}' ? '{' : '[')) return false; }
  }
  return depth == 0 && !quoted;
}
const char *faultCode(Fault fault) {
  switch (fault) {
    case Fault::None: return ""; case Fault::Died: return "HOST_EXITED"; case Fault::Deadline: return "HOST_DEADLINE";
    case Fault::Protocol: return "HOST_PROTOCOL"; case Fault::Audio: return "HOST_INVALID_AUDIO";
    case Fault::Control: return "HOST_CONTROL_FAILED"; case Fault::Shape: return "HOST_AUDIO_SHAPE";
  }
  return "HOST_UNKNOWN";
}
} // namespace ayotbi::host
