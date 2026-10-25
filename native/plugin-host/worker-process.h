#pragma once
#include "host-ipc.h"
#include <juce_core/juce_core.h>
#include <mutex>

namespace ayotbi::host {
class WorkerProcess final {
public:
  WorkerProcess();
  ~WorkerProcess();
  bool start(const juce::File &executable, const juce::String &mode, juce::String &error);
  bool request(const juce::var &input, juce::var &output, int timeoutMs = 3000);
  void stop();
  void terminate();
  bool running();
  SharedAudio *audio() const { return shared; }
  int processId() const { return pid; }
private:
  std::mutex control;
  int socket = -1, memory = -1, pid = -1;
  SharedAudio *shared = nullptr;
};
juce::File workerExecutable();
} // namespace ayotbi::host
