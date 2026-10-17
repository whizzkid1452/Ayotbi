#pragma once
#include "bridge-session.h"
#include <httplib.h>
#include <thread>

namespace ayotbi {
class BridgeHttpServer {
public:
  explicit BridgeHttpServer(BridgeSession &session);
  ~BridgeHttpServer();
  bool start();

private:
  BridgeSession &session;
  httplib::Server server;
  std::thread thread;
  std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);
};
} // namespace ayotbi
