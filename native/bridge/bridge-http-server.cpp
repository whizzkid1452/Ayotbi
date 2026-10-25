#include "bridge-http-server.h"
#include <future>

namespace ayotbi {
BridgeHttpServer::BridgeHttpServer(BridgeSession &state) : session(state) {
  server.set_payload_max_length(96 * 1024);
  server.set_read_timeout(3);
  server.set_write_timeout(3);
  server.set_keep_alive_max_count(10);
  server.new_task_queue = [] { return new httplib::ThreadPool(2); };
  auto handler = [this](const httplib::Request &request, httplib::Response &response) {
    if (request.remote_addr != "127.0.0.1" ||
        request.get_header_value("Host") != "127.0.0.1:45821") {
      response.status = 403;
      return;
    }
    const auto requestOrigin = juce::String(request.get_header_value("Origin"));
    if (requestOrigin == session.origin) {
      response.set_header("Access-Control-Allow-Origin", requestOrigin.toStdString());
      response.set_header("Vary", "Origin");
      response.set_header("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
      response.set_header("Access-Control-Allow-Headers", "Content-Type, Authorization");
      response.set_header("Access-Control-Allow-Private-Network", "true");
    }
    response.set_header("Cache-Control", "no-store");
    auto promise = std::make_shared<std::promise<Reply>>();
    auto future = promise->get_future();
    const auto method = juce::String(request.method), path = juce::String(request.path);
    const auto authorization = juce::String(request.get_header_value("Authorization")),
               body = juce::String(request.body);
    juce::MessageManager::callAsync([active = alive, state = &session, promise, method, path,
                                     requestOrigin, authorization, body] {
      if (!active->load())
        return;
      promise->set_value(state->handle(method, path, requestOrigin, authorization, body));
    });
    if (future.wait_for(std::chrono::seconds(5)) != std::future_status::ready) {
      response.status = 504;
      response.set_content(
          "{\"code\":\"RESULT_PENDING\",\"message\":\"명령 결과를 확인해 주세요.\"}",
          "application/json");
      return;
    }
    const auto result = future.get();
    response.status = result.status;
    response.set_content(juce::JSON::toString(result.body, true).toStdString(),
                         "application/json; charset=utf-8");
  };
  server.Get("/.*", handler);
  server.Post("/.*", handler);
  server.Options("/.*", handler);
}
BridgeHttpServer::~BridgeHttpServer() {
  alive->store(false);
  server.stop();
  if (thread.joinable())
    thread.join();
}
bool BridgeHttpServer::start() {
  if (!server.bind_to_port("127.0.0.1", 45821))
    return false;
  thread = std::thread([this] { server.listen_after_bind(); });
  return true;
}
} // namespace ayotbi
