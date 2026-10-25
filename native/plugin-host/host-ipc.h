#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <string>

namespace ayotbi::host {
constexpr std::uint32_t magic = 0x41594f54, version = 1;
constexpr int maximumFrames = 4096, ringSize = 8, maximumParameters = 65536;
constexpr std::size_t maximumMessageBytes = 16 * 1024 * 1024, maximumStateBytes = 4 * 1024 * 1024;
enum class Fault : std::uint32_t { None, Died, Deadline, Protocol, Audio, Control, Shape };
struct AudioSlot {
  std::atomic<std::uint32_t> state{0}; // 0 free, 1 input, 2 output
  std::uint32_t frames = 0;
  std::array<std::array<float, maximumFrames>, 2> channels{};
};
struct SharedAudio {
  std::uint32_t signature = magic, protocol = version;
  std::atomic<std::uint32_t> fault{0}, parameterCount{0}, changes{0}, latency{0}, processedAudioBlocks{0}, changedAudioBlocks{0};
  std::array<std::atomic<float>, maximumParameters> current{}, desired{};
  std::array<std::atomic<std::uint32_t>, maximumParameters> dirty{};
  std::array<AudioSlot, ringSize> slots{};
};
static_assert(std::atomic<std::uint32_t>::is_always_lock_free && std::atomic<float>::is_always_lock_free);
void fail(SharedAudio &shared, Fault fault);
void configureSocket(int fd);
bool writeFrame(int fd, const std::string &message, int timeoutMs);
bool readFrame(int fd, std::string &message, int timeoutMs);
bool boundedJsonDepth(const std::string &message);
const char *faultCode(Fault fault);
} // namespace ayotbi::host
