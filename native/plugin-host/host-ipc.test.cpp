#include "worker-process.h"
#include <cassert>
#include <chrono>
#include <iostream>
#include <sys/socket.h>
#include <unistd.h>

using namespace ayotbi::host;
int main(int argc, char **argv) {
  if (argc != 2) return 2;
  const auto worker = juce::File(argv[1]);
  for (const auto &mode : {"test-crash", "test-hang", "test-malformed"}) {
    WorkerProcess process; juce::String error;
    assert(process.start(worker, "test-ok", error));
    juce::var initial; auto *probe = new juce::DynamicObject(); probe->setProperty("type", "probe");
    assert(process.request(juce::var(probe), initial));
    juce::var response; auto *request = new juce::DynamicObject(); request->setProperty("type", mode);
    const auto before = std::chrono::steady_clock::now();
    assert(!process.request(juce::var(request), response, 200));
    assert(std::chrono::steady_clock::now() - before < std::chrono::seconds(2));
    assert(process.audio() && process.audio()->fault.load() != 0);
    assert(!process.running());
  }
  {
    WorkerProcess process; juce::String error; juce::var response;
    assert(process.start(worker, "test-ok", error));
    auto *request = new juce::DynamicObject(); request->setProperty("type", "probe");
    assert(process.request(juce::var(request), response)); assert(process.running());
  }
  assert(!boundedJsonDepth(std::string(65, '[') + std::string(65, ']')));
  assert(boundedJsonDepth("{\"quoted\":\"[[[\\\"\"}"));
  assert(!boundedJsonDepth("[}"));
  int sockets[2]; assert(::socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
  configureSocket(sockets[0]); configureSocket(sockets[1]);
  const std::uint32_t invalid[3]{magic, version, 0xffffffff};
  ::write(sockets[0], invalid, sizeof(invalid)); std::string message;
  assert(!readFrame(sockets[1], message, 100)); assert(message.empty());
  ::close(sockets[0]); ::close(sockets[1]);
  std::cout << "worker crash/hang/protocol deadline, shared mapping lifetime, strict frame limits: ok\n";
}
