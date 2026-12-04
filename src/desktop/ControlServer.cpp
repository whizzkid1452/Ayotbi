#include "ControlServer.h"

#include <juce_events/juce_events.h>

#include <atomic>

namespace ayotbi::desktop {
namespace {

using control::Json;

struct PendingCall {
    enum class State { waiting, running, cancelled };
    std::atomic<State> state { State::waiting };
    juce::WaitableEvent completed;
    Json response;
};

bool authenticated(std::string_view expected, std::string_view provided)
{
    if (provided.size() != expected.size()) return false;

    unsigned int difference = 0;
    for (std::size_t i = 0; i < expected.size(); ++i)
        difference |= static_cast<unsigned char>(expected[i]) ^ static_cast<unsigned char>(provided[i]);

    return difference == 0;
}

}

ControlServer::ControlServer(Dispatch dispatch, juce::File directory)
    : Thread("Ayotbi control"), token_(control::secureToken()), instanceId_(juce::Uuid().toString().toStdString()), dispatch_(std::move(dispatch))
{
    if (!listener_.createListener(0, "127.0.0.1"))
        throw std::runtime_error("Could not listen on loopback for CLI requests");

    if (directory == juce::File()) directory = control::sessionDirectory();
    descriptor_ = directory.getChildFile(juce::String(instanceId_) + ".json");
    control::writePrivateJson(descriptor_, { { "protocolVersion", control::protocolVersion },
        { "instanceId", instanceId_ }, { "port", listener_.getBoundPort() }, { "token", token_ } });
    if (!startThread()) {
        descriptor_.deleteFile();
        throw std::runtime_error("Could not start control listener");
    }
}

ControlServer::~ControlServer()
{
    signalThreadShouldExit();
    listener_.close();
    waitForThreadToExit(-1);
    descriptor_.deleteFile();
}

void ControlServer::run()
{
    while (!threadShouldExit()) {
        const std::unique_ptr<juce::StreamingSocket> connection(listener_.waitForNextConnection());
        if (!connection) break;
        serve(*connection);
    }
}

void ControlServer::serve(juce::StreamingSocket& socket)
{
    const auto stopped = [this] { return threadShouldExit(); };
    Json id;
    Json request;
    try {
        request = control::readFrame(socket, 2000, stopped);
        if (!request.is_object()) throw std::invalid_argument("Expected a JSON-RPC request");
        id = request.value("id", Json());
        if (request.at("jsonrpc") != "2.0" || !id.is_string() || !request.at("params").is_object())
            throw std::invalid_argument("Invalid JSON-RPC envelope");

        if (!authenticated(token_, request.at("token").get_ref<const std::string&>())) {
            control::writeFrame(socket, control::rpcError(id, -32001, "unauthorized", "Invalid control token"), stopped);
            return;
        }
        if (request.at("protocolVersion") != control::protocolVersion)
            throw std::invalid_argument("Unsupported control protocol version");

        auto requestedMethod = request.at("method").get<std::string>();
        auto requestedParams = std::move(request.at("params"));
        auto pending = std::make_shared<PendingCall>();
        if (!juce::MessageManager::callAsync([pending, dispatch = dispatch_, id, method = std::move(requestedMethod), params = std::move(requestedParams)] {
            auto expected = PendingCall::State::waiting;
            if (!pending->state.compare_exchange_strong(expected, PendingCall::State::running)) return;

            try {
                pending->response = { { "jsonrpc", "2.0" }, { "id", id }, { "result", dispatch(method, params) } };
            } catch (const std::exception& error) {
                pending->response = control::rpcError(id, -32602, "invalid_request", error.what());
            }
            pending->completed.signal();
        })) {
            control::writeFrame(socket, control::rpcError(id, -32002, "app_closing", "App message loop is closing"), stopped);
            return;
        }

        const auto deadline = juce::Time::getMillisecondCounterHiRes() + control::responseTimeoutMs - 1000;
        while (!stopped() && juce::Time::getMillisecondCounterHiRes() < deadline) {
            if (!pending->completed.wait(50)) continue;

            control::writeFrame(socket, pending->response, stopped);
            return;
        }

        auto expected = PendingCall::State::waiting;
        const bool cancelled = pending->state.compare_exchange_strong(expected, PendingCall::State::cancelled);
        if (!stopped())
            control::writeFrame(socket, control::rpcError(id, -32003, cancelled ? "request_cancelled" : "outcome_unknown",
                cancelled ? "App did not start the request before the deadline" : "Check the original request before retrying"), stopped);
    } catch (const std::exception&) {
        // A disconnected peer may already have stopped reading.
        try { control::writeFrame(socket, control::rpcError(id, -32600, "invalid_frame", "Could not exchange a complete control frame"), stopped); }
        catch (const std::exception&) { return; }
    }
}

}
