#include "control/ControlWire.h"

#include "process/Command.h"
#include "project/ProjectJson.h"
#include "storage/JuceFilePath.h"

#include <atomic>
#include <chrono>
#include <future>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {

using ayotbi::control::Json;
using namespace ayotbi::control;

class RequestFailure : public std::exception {
public:
    explicit RequestFailure(Json detail) : detail(std::move(detail)) {}
    Json detail;
};

std::string newId() { return juce::Uuid().toString().toStdString(); }

Json fail(std::string code, std::string message)
{
    return { { "ok", false }, { "code", std::move(code) }, { "message", std::move(message) } };
}

struct Endpoint {
    std::string id, token;
    int port;
};

Json call(const Endpoint& endpoint, std::string_view method, const Json& params)
{
    juce::StreamingSocket socket;
    if (!socket.connect("127.0.0.1", endpoint.port, 1000))
        throw RequestFailure(fail("session_unavailable", "Cannot connect to the selected Ayotbi session"));

    const auto id = newId();
    Json reply;
    try {
        writeFrame(socket, { { "jsonrpc", "2.0" }, { "id", id }, { "method", method }, { "params", params },
            { "protocolVersion", protocolVersion }, { "token", endpoint.token } });
        reply = readFrame(socket, responseTimeoutMs);
        if (reply.at("id") != id || reply.at("jsonrpc") != "2.0") throw std::runtime_error("Mismatched session response");
    } catch (const std::exception& error) {
        auto problem = fail("outcome_unknown", error.what());
        if (params.contains("requestId")) problem["requestId"] = params.at("requestId");
        if (params.contains("generation")) problem["generation"] = params.at("generation");
        throw RequestFailure(std::move(problem));
    }

    if (reply.contains("error")) {
        const auto& error = reply.at("error");
        auto problem = fail(error.at("data").at("code").get<std::string>(), error.at("message").get<std::string>());
        if (params.contains("requestId")) problem["requestId"] = params.at("requestId");
        if (params.contains("generation")) problem["generation"] = params.at("generation");
        throw RequestFailure(std::move(problem));
    }

    return reply.at("result");
}

std::vector<Endpoint> sessions(std::string_view requested, const juce::File& directory = sessionDirectory())
{
    std::vector<Endpoint> result;
    for (const auto& file : directory.findChildFiles(juce::File::findFiles, false, "*.json")) {
        try {
            const auto row = readSession(file);
            auto id = row.at("instanceId").get<std::string>();
            if (!requested.empty() && requested != id) continue;
            const auto port = row.at("port").get<int>();
            if (id != file.getFileNameWithoutExtension().toStdString() || row.at("protocolVersion") != protocolVersion
                || port <= 0 || port > 65535) continue;

            Endpoint endpoint { std::move(id), row.at("token").get<std::string>(), port };
            juce::StreamingSocket probe;
            if (probe.connect("127.0.0.1", port, 250)) result.push_back(std::move(endpoint));
        } catch (const std::exception&) {
            // Descriptors for recently closed sessions can vanish during discovery.
        }
    }
    return result;
}

std::string camelCase(std::string_view flag)
{
    std::string name;
    bool upper = false;
    for (const auto c : flag) {
        if (c == '-') { upper = true; continue; }
        name += upper && c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
        upper = false;
    }
    return name;
}

Json fileJson(const std::string& path)
{
    const auto file = juce::File::getCurrentWorkingDirectory().getChildFile(juce::String::fromUTF8(path.c_str()));
    if (!file.existsAsFile() || file.getSize() > 1024 * 1024) throw std::runtime_error("Cannot read control JSON file");
    return ayotbi::project::detail::parseCheckedJson(file.loadFileAsString().toStdString());
}

Json commandArgs(const std::vector<std::string>& args, const Json& schema)
{
    if (args.size() == 4 && args[2] == "--file") return fileJson(args[3]);

    auto output = Json::object();
    const auto& properties = schema.at("properties");
    for (std::size_t i = 2; i < args.size(); i += 2) {
        if (!args[i].starts_with("--") || i + 1 == args.size()) throw std::invalid_argument("Expected --argument value");
        const auto key = camelCase(std::string_view(args[i]).substr(2));
        if (output.contains(key) || !properties.contains(key)) throw std::invalid_argument("Unknown or duplicate argument " + key);

        output[key] = properties.at(key).at("type") == "string" ? Json(args[i + 1]) : Json::parse(args[i + 1]);
    }
    return output;
}

Json envelope(const Endpoint& endpoint)
{
    const auto status = call(endpoint, "context.get", Json::object());
    return { { "generation", status.at("generation") }, { "baseRevision", status.at("revision") },
        { "requestId", newId() }, { "commandVersion", status.at("commandVersion") } };
}

int output(const Json& value)
{
    std::cout << value.dump(2) << '\n';
    return value.is_object() && (value.value("ok", true) == false || value.value("state", std::string()) == "failed"
        || value.value("state", std::string()) == "cancelled") ? 1 : 0;
}

int bridge(const Endpoint& endpoint)
{
    for (std::string line; std::getline(std::cin, line);) {
        Json id;
        auto reply = Json::object();
        try {
            const auto request = ayotbi::project::detail::parseCheckedJson(line);
            id = request.at("id");
            if (!id.is_string() && !id.is_number_integer()) throw std::invalid_argument("Expected a string or integer request ID");

            reply["result"] = call(endpoint, request.at("method").get<std::string>(), request.value("params", Json::object()));
        } catch (const RequestFailure& error) {
            reply["error"] = error.detail;
        } catch (const std::exception& error) {
            reply["error"] = fail("invalid_request", error.what());
        }
        reply["id"] = std::move(id);
        std::cout << reply.dump() << std::endl;
    }
    return 0;
}

#if AYOTBI_CONTROL_TESTING
int verify(const std::string& application)
{
    using namespace std::chrono_literals;
    const auto scratch = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("ayotbi-control-" + juce::Uuid().toString());
    if (scratch.createDirectory().failed()) throw std::runtime_error("Cannot create the test directory");

    const auto links = scratch.getChildFile("sessions");
    const auto workspace = scratch.getChildFile("workspace");
    const auto app = juce::File::getCurrentWorkingDirectory().getChildFile(juce::String::fromUTF8(application.c_str()));
    std::atomic_bool stop { false };
    ayotbi::process::Command launch;
    launch.arguments = { app.getFullPathName().toStdString(), "--control", "--control-test-instance", "--workspace",
        workspace.getFullPathName().toStdString(), "--demo" };
    launch.workingDirectory = ayotbi::storage::filePath(scratch);
    launch.environment = ayotbi::process::currentEnvironment();
    launch.environment["AYOTBI_CONTROL_DIR"] = links.getFullPathName().toStdString();
    launch.timeoutMs = 45000;
    launch.cancelled = [&stop] { return stop.load(); };
    auto child = std::async(std::launch::async, [&launch] { return ayotbi::process::run(launch); });

    auto result = Json { { "ok", true }, { "checks", Json::array() } };
    const auto require = [&](bool expected, const char* name) {
        if (!expected) throw std::runtime_error(name);
        result["checks"].push_back(name);
    };
    const auto waitUntil = [&](auto ready) {
        const auto deadline = std::chrono::steady_clock::now() + 15s;
        while (std::chrono::steady_clock::now() < deadline && child.wait_for(0ms) == std::future_status::timeout) {
            if (ready()) return true;
            std::this_thread::sleep_for(50ms);
        }
        return false;
    };

    try {
        std::vector<Endpoint> found;
        require(waitUntil([&] { found = sessions("", links); return found.size() == 1; }), "Desktop listener opened");
        const auto& endpoint = found.front();
        const auto request = [&](std::string_view method, const Json& params = Json::object()) { return call(endpoint, method, params); };

        Json before;
        require(waitUntil([&] {
            before = request("context.get", { { "section", "tracks" } });
            return !before.at("busy").get<bool>() && !before.at("data").empty();
        }), "Demo song loaded");

        bool rejected = false;
        try {
            (void)call({ endpoint.id, "invalid-token", endpoint.port }, "context.get", Json::object());
        } catch (const RequestFailure& error) {
            rejected = error.detail.at("code") == "unauthorized";
        }
        require(rejected, "Invalid session token rejected");

        const auto catalogue = request("commands.list");
        require(std::ranges::any_of(catalogue, [](const Json& command) { return command.at("name") == "track.set_gain"; }),
            "Gain command is discoverable");

        const auto track = request("context.get", { { "section", "trackOrder" } }).at("data").at(0).get<std::string>();
        const auto gainBefore = before.at("data").at(track).at("gainDb");
        auto select = envelope(endpoint);
        select.update(Json { { "name", "workspace.select_track" }, { "args", { { "trackId", track } } } });
        require(request("operation.invoke", select).at("ok") == true
            && request("context.get").at("selectedTrackId") == track, "Arrangement selection is visible to the CLI");

        auto edit = envelope(endpoint);
        edit["commands"] = Json::array({ { { "name", "track.set_gain" }, { "args", { { "trackId", track }, { "gainDb", -6.0 } } } } });
        auto stale = edit;
        stale["requestId"] = newId();
        auto readOnly = edit;
        readOnly["prepare"] = false;
        const auto inspected = request("edit.preview", readOnly);
        require(inspected.at("ok") == true && !inspected.contains("prepared")
            && request("context.get").at("revision") == edit.at("baseRevision"), "Read-only preview leaves no prepared ticket");
        const auto prepared = request("edit.preview", edit);
        require(inspected.at("changes") == prepared.at("changes"), "Read-only and prepared previews show the same changes");
        require(prepared.at("ok") == true && request("context.get").at("revision") == edit.at("baseRevision"), "Preview leaves the song unchanged");
        const auto staleTicket = request("edit.preview", stale).at("prepared");
        const auto ticket = prepared.at("prepared");
        const auto applied = request("edit.apply", ticket);
        const auto gain = [&] { return request("context.get", { { "section", "tracks" } }).at("data").at(track).at("gainDb"); };
        require(applied.at("ok") == true && gain() == -6.0, "Selected track changed to -6 dB");
        require(request("edit.apply", ticket) == applied, "Apply retry returns the same outcome");
        require(request("edit.result", { { "requestId", edit.at("requestId") }, { "generation", edit.at("generation") } }) == applied,
            "Result query returns the applied transaction");
        require(request("edit.apply", staleTicket).at("ok") == false && gain() == -6.0, "Stale preview is rejected");
        require(request("edit.undo", envelope(endpoint)).at("ok") == true && gain() == gainBefore,
            "Undo restores the selected track");
        require(request("edit.redo", envelope(endpoint)).at("ok") == true && gain() == -6.0,
            "Redo reapplies the same gain");
    } catch (const std::exception& error) {
        result["ok"] = false;
        result["message"] = error.what();
    }
    stop.store(true);
    const auto childResult = child.get();
    if (!result.at("ok").get<bool>()) result["desktopLog"] = childResult.error + childResult.output;

    scratch.deleteRecursively();
    return output(result);
}
#endif

int run(std::vector<std::string> args)
{
    std::string requested;
    if (args.size() >= 2 && args.front() == "--session") {
        requested = args[1];
        args.erase(args.begin(), args.begin() + 2);
    }
    if (args.empty() || args.front() == "--help") {
        std::cout << "ayotbi-control [--session ID] sessions | commands | query [SECTION] [--json] | "
            "call NAME [--file FILE | --param VALUE ...] | preview --file FILE | apply --file FILE | undo | redo | "
            "result GENERATION REQUEST_ID | bridge --stdio\n";
        return args.empty() ? 2 : 0;
    }

#if AYOTBI_CONTROL_TESTING
    if (args[0] == "--verify" && args.size() == 2) return verify(args[1]);
#endif

    const auto endpoints = sessions(requested);
    if (args[0] == "sessions" && args.size() == 1) {
        auto listed = Json::array();
        for (const auto& endpoint : endpoints) {
            try {
                auto status = call(endpoint, "context.get", Json::object());
                status["instanceId"] = endpoint.id;
                listed.push_back(std::move(status));
            } catch (const RequestFailure&) {
                continue;
            }
        }
        return output(listed);
    }
    if (endpoints.size() != 1)
        throw RequestFailure(fail(endpoints.empty() ? "no_session" : "ambiguous_session",
            endpoints.empty() ? "Launch Ayotbi with --control before connecting" : "Select an app with --session ID"));

    const auto& endpoint = endpoints.front();
    if (args[0] == "bridge" && args.size() == 2 && args[1] == "--stdio") return bridge(endpoint);
    if (args[0] == "commands" && args.size() == 1)
        return output(call(endpoint, "commands.list", Json::object()));
    if (args[0] == "query") {
        if (args.back() == "--json") args.pop_back();
        if (args.size() == 4 && args[1] == "pluginParameters" && args[2] == "--plugin-id")
            return output(call(endpoint, "context.get", { { "section", args[1] }, { "pluginId", args[3] } }));
        if (args.size() > 2) throw std::invalid_argument("Expected a context section");
        return output(call(endpoint, "context.get", { { "section", args.size() == 2 ? args[1] : "summary" } }));
    }
    if ((args[0] == "preview" || args[0] == "apply") && args.size() == 3 && args[1] == "--file")
        return output(call(endpoint, "edit." + args[0], fileJson(args[2])));
    if ((args[0] == "undo" || args[0] == "redo") && args.size() == 1)
        return output(call(endpoint, "edit." + args[0], envelope(endpoint)));
    if (args[0] == "result" && args.size() == 3)
        return output(call(endpoint, "edit.result", { { "generation", args[1] }, { "requestId", args[2] } }));

    if (args[0] == "call" && args.size() >= 2) {
        const auto commands = call(endpoint, "commands.list", Json::object());
        const auto command = std::ranges::find_if(commands, [&](const auto& row) { return row.at("name") == args[1]; });
        if (command == commands.end()) return output(fail("unknown_command", args[1]));

        auto params = envelope(endpoint);
        Json intent { { "name", args[1] }, { "args", commandArgs(args, command->at("inputSchema")) } };
        if (command->at("effect") != "edit") {
            params.update(intent);
            return output(call(endpoint, "operation.invoke", params));
        }

        params["commands"] = Json::array({ std::move(intent) });
        const auto planned = call(endpoint, "edit.preview", params);
        return output(planned.at("ok") == true ? call(endpoint, "edit.apply", planned.at("prepared")) : planned);
    }

    throw std::invalid_argument("Invalid command arguments. Run ayotbi-control --help");
}

int execute(const std::vector<std::string>& args)
{
    try {
        return run(args);
    } catch (const RequestFailure& failure) {
        return output(failure.detail);
    } catch (const std::exception& error) {
        output(fail("invalid_request", error.what()));
        return 2;
    }
}

}

#if JUCE_WINDOWS
int wmain(int argc, wchar_t* argv[])
{
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) args.push_back(juce::String(argv[i]).toStdString());
    return execute(args);
}
#else
int main(int argc, char* argv[]) { return execute({ argv + 1, argv + argc }); }
#endif
