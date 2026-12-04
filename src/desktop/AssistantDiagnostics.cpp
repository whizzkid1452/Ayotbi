#include "AssistantDiagnostics.h"

#include "ayotbi/BuildInfo.h"
#include "storage/JuceFilePath.h"

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <thread>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace ayotbi::desktop {
namespace {

using control::Json;
namespace fs = std::filesystem;

constexpr std::size_t segmentBytes = 1'000'000, retainedBytes = 50'000'000, queueLimit = 512;
constexpr auto retainedFor = std::chrono::hours(24 * 7);
constexpr std::string_view workerPrefix = "ayotbi-diagnostic ";

bool among(std::string_view value, std::initializer_list<std::string_view> allowed)
{
    return std::ranges::find(allowed, value) != allowed.end();
}

bool uuid(std::string_view text)
{
    if (text.size() != 36) return false;
    for (std::size_t index = 0; index < text.size(); ++index) {
        const auto expectedDash = index == 8 || index == 13 || index == 18 || index == 23;
        const auto ch = text[index];
        if (expectedDash ? ch != '-' : !((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) return false;
    }
    return true;
}

std::string taskId(const Json& event, const char* key)
{
    const auto field = event.find(key);
    if (field == event.end() || !field->is_string()) return {};
    const auto& value = field->get_ref<const std::string&>();
    return uuid(value) ? value : std::string();
}

std::string timestamp(juce::Time time = juce::Time::getCurrentTime())
{
    const auto ms = time.toMilliseconds();
    auto seconds = static_cast<std::time_t>(ms / 1000);
    std::tm utc {};
#ifdef _WIN32
    gmtime_s(&utc, &seconds);
#else
    gmtime_r(&seconds, &utc);
#endif
    char date[24] {}, fraction[8] {};
    std::strftime(date, sizeof date, "%Y-%m-%dT%H:%M:%S", &utc);
    std::snprintf(fraction, sizeof fraction, ".%03dZ", static_cast<int>(ms % 1000));
    return std::string(date) + fraction;
}

bool modelIdentifier(std::string_view name)
{
    return !name.empty() && name.size() <= 72 && std::ranges::all_of(name, [](char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')
            || ch == '.' || ch == ':' || ch == '-' || ch == '_' || ch == '/';
    });
}

Json sanitizedEvent(const Json& raw, bool includeDesktop = false)
{
    if (!raw.is_object()) return {};
    const auto stage = raw.value("stage", std::string());
    const auto phase = raw.value("phase", std::string());
    const bool desktopStage = includeDesktop && among(stage, { "action", "worker_process", "ui_dispatch" });
    if ((!desktopStage && !among(stage, { "worker_ready", "worker_response", "model_request", "model_validation", "model_setup", "control_rpc",
        "checkpoint_open", "checkpoint_read", "checkpoint_write", "task_link", "edit_gain", "edit_apply", "edit_undo",
        "edit_review", "edit_reconcile", "edit_outcome", "hosted_response" }))
        || !among(phase, { "start", "end" })) return {};

    const auto span = taskId(raw, "span_id");
    if (span.empty()) return {};
    Json output = { { "stage", stage }, { "phase", phase }, { "span_id", span } };
    if (const auto parent = taskId(raw, "parent_span_id"); !parent.empty()) output["parent_span_id"] = parent;
    if (const auto task = taskId(raw, "task_id"); !task.empty()) output["task_id"] = task;

    const auto text = [&](const char* name, std::initializer_list<std::string_view> values) {
        const auto value = raw.value(name, std::string());
        if (among(value, values)) output[name] = value;
    };
    text("outcome", { "ok", "error", "cancelled", "unknown" });
    text("error_code", { "timeout", "aborted", "http_error", "invalid_json", "invalid_schema", "connection_failed", "operation_failed",
        "session_unavailable", "connection_lost", "invalid_response", "edit_rejected", "task_busy", "task_changed",
        "wrong_generation", "stale_revision", "preview_required", "outcome_unknown", "unknown_request",
        "request_id_conflict", "invalid_target", "no_change", "worker_start_failed", "worker_timeout", "worker_output_limit",
        "worker_control_failed", "worker_exit_failed", "worker_invalid_response", "worker_failed", "worker_thread_failed",
        "panel_closed", "ui_dispatch_failed" });
    text("provider", { "ollama", "qwen", "openai", "anthropic", "hosted" });
    text("result_kind", { "preview", "choice", "conflict", "reading", "clarify", "unsupported", "operations",
        "updating", "applied", "no_change", "undone", "error", "idle", "cancelled", "unknown" });
    text("finish_reason", { "stop", "length", "tool_calls", "content_filter" });
    text("method", { "context.get", "assistant.hostedSession", "edit.preview", "edit.apply", "edit.undo", "edit.result" });
    text("operation", { "assistant", "summary", "tracks", "audioClips" });
    for (const auto key : { "duration_ms", "timeout_ms", "http_status", "input_tokens", "output_tokens", "attempt" }) {
        if (const auto value = raw.find(key); value != raw.end() && value->is_number()) {
            const auto amount = value->get<double>();
            if (amount >= 0 && amount <= 1'000'000'000) output[key] = amount;
        }
    }
    for (const auto key : { "gain_before_db", "gain_after_db" }) {
        if (const auto value = raw.find(key); value != raw.end() && value->is_number()) {
            const auto amount = value->get<double>();
            if (amount >= -200 && amount <= 200) output[key] = amount;
        }
    }
    const auto revision = raw.value("revision", std::string());
    if (!revision.empty() && revision.size() <= 20 && revision.find_first_not_of("0123456789") == std::string::npos)
        output["revision"] = revision;

    const auto serverId = raw.value("server_request_id", std::string());
    if (serverId.size() == 43 && serverId.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") == std::string::npos)
        output["server_request_id"] = serverId;

    const auto model = raw.value("model", std::string());
    if (modelIdentifier(model)) output["model"] = model;

    return output;
}

bool logSegment(const fs::directory_entry& entry)
{
    const auto name = entry.path().filename().string();
    return name.starts_with("assistant-") && name.ends_with(".jsonl") && fs::is_regular_file(entry.symlink_status());
}

void pruneSegments(const fs::path& directory)
{
    std::vector<std::pair<fs::file_time_type, fs::path>> files;
    std::uintmax_t total = 0;
    const auto expiration = fs::file_time_type::clock::now() - retainedFor;

    for (const auto& entry : fs::directory_iterator(directory)) {
        if (!logSegment(entry)) continue;
        const auto modified = entry.last_write_time();
        if (modified <= expiration) {
            fs::remove(entry.path());
            continue;
        }
        total += entry.file_size();
        files.emplace_back(modified, entry.path());
    }
    std::ranges::sort(files);
    for (const auto& [modified, path] : files) {
        if (total + segmentBytes <= retainedBytes) break;
        const auto bytes = fs::file_size(path);
        if (fs::remove(path)) total -= bytes;
    }
}

void prepareDirectory(const fs::path& directory)
{
    fs::create_directories(directory);
    if (!fs::is_directory(fs::symlink_status(directory))) throw std::runtime_error("Invalid diagnostics directory");
#ifndef _WIN32
    fs::permissions(directory, fs::perms::owner_all);
#endif
}

void createSegment(const fs::path& path)
{
#ifndef _WIN32
    const auto fd = ::open(path.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW | O_CLOEXEC, S_IRUSR | S_IWUSR);
    if (fd < 0) throw std::runtime_error("Cannot create diagnostics segment");
    ::close(fd);
#else
    std::ofstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("Cannot create diagnostics segment");
#endif
}

}

class AssistantDiagnostics {
public:
    AssistantDiagnostics() : writer_([this] { writeQueued(); }) {}
    ~AssistantDiagnostics()
    {
        {
            const std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        changed_.notify_one();
        writer_.join();
    }

    void push(std::string event)
    {
        {
            const std::lock_guard lock(mutex_);
            if (queue_.size() == queueLimit) {
                ++dropped_;
                return;
            }
            queue_.push_back(std::move(event));
        }
        changed_.notify_one();
    }

private:
    void writeQueued()
    {
        std::ofstream stream;
        std::size_t size = 0, failedWrites = 0;
        std::int64_t segmentDay = -1;
        bool failureReported = false;

        for (;;) {
            std::string event;
            std::size_t dropped = 0;
            {
                std::unique_lock lock(mutex_);
                changed_.wait(lock, [&] { return stopping_ || !queue_.empty(); });
                if (queue_.empty()) return;
                event = std::move(queue_.front());
                queue_.pop_front();
                std::swap(dropped, dropped_);
            }

            try {
                const auto now = juce::Time::currentTimeMillis();
                const auto day = now / 86'400'000;
                if (!stream || !stream.is_open() || size + event.size() + 512 > segmentBytes || day != segmentDay) {
                    stream.close();
                    stream.clear();
                    const auto directory = storage::filePath(assistantDiagnosticsDirectory());
                    prepareDirectory(directory);
                    pruneSegments(directory);
                    const auto path = directory / ("assistant-" + std::to_string(now) + "-" + juce::Uuid().toDashedString().toStdString() + ".jsonl");
                    createSegment(path);
                    stream.open(path, std::ios::out | std::ios::binary | std::ios::app);
                    size = 0;
                    segmentDay = day;
                }
                if (dropped + failedWrites != 0) {
                    const auto summary = Json { { "schema_version", 1 }, { "ts", timestamp() },
                        { "event_id", juce::Uuid().toDashedString().toStdString() }, { "component", "desktop" },
                        { "stage", "log_dropped" }, { "phase", "end" }, { "outcome", "error" },
                        { "dropped_events", dropped + failedWrites } }.dump() + "\n";
                    stream << summary;
                    size += summary.size();
                }
                stream << event << '\n' << std::flush;
                if (!stream) throw std::runtime_error("Cannot write diagnostics event");

                size += event.size() + 1;
                failedWrites = 0;
                failureReported = false;
            } catch (const std::exception&) {
                failedWrites += dropped + 1;
                stream.close();
                if (!failureReported) juce::Logger::outputDebugString("Ayotbi cannot write AI diagnostics");
                failureReported = true;
            }
        }
    }

    std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<std::string> queue_;
    bool stopping_ = false;
    std::size_t dropped_ = 0;
    std::thread writer_;
};

juce::File assistantDiagnosticsDirectory()
{
    const auto configured = juce::SystemStats::getEnvironmentVariable("AYOTBI_ASSIST_LOG_DIR", {});
    if (juce::File::isAbsolutePath(configured)) return juce::File(configured);
#if JUCE_MAC
    return juce::File::getSpecialLocation(juce::File::userHomeDirectory).getChildFile("Library/Logs/Ayotbi/assistant");
#else
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Ayotbi/Logs/assistant");
#endif
}

namespace {

using ReadEvent = std::function<void(const Json&, juce::Time)>;

void visitAssistantLogs(const ReadEvent& visit)
{
    const auto directory = storage::filePath(assistantDiagnosticsDirectory());
    if (!fs::exists(directory)) return;
    if (!fs::is_directory(fs::symlink_status(directory))) throw std::runtime_error("Invalid diagnostics directory");

    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(directory)) {
        if (logSegment(entry)) files.push_back(entry.path());
    }
    std::ranges::sort(files);

    for (const auto& path : files) {
        std::ifstream file(path, std::ios::binary);
        if (!file) {
            if (!fs::exists(path)) continue; // The writer may have just rotated this segment.
            throw std::runtime_error("Cannot read diagnostics segment");
        }

        std::string line;
        while (std::getline(file, line)) {
            if (line.size() > 4096) continue;
            const auto raw = Json::parse(line, nullptr, false);
            if (!raw.is_object()) continue;
            Json event;
            juce::Time time;
            try {
                if (raw.value("schema_version", 0) != 1) continue;
                event = sanitizedEvent(raw, true);
                if (event.is_null()) continue;

                const auto trace = taskId(raw, "trace_id");
                const auto id = taskId(raw, "event_id");
                const auto action = raw.value("action", std::string());
                const auto component = raw.value("component", std::string());
                const auto version = raw.value("app_version", std::string());
                const auto logTime = raw.value("ts", std::string());
                time = juce::Time::fromISO8601(juce::String::fromUTF8(logTime.c_str()));
                if (id.empty() || trace.empty() || time.toMilliseconds() <= 0
                    || !among(action, { "inspect", "apply", "undo", "cancel", "refresh", "restore", "model", "choose", "resolve" })
                    || !among(component, { "desktop", "worker" })) continue;

                event["schema_version"] = 1;
                event["event_id"] = id;
                event["ts"] = timestamp(time);
                event["trace_id"] = trace;
                event["action"] = action;
                event["component"] = component;
                if (version.size() <= 32 && !version.empty() && version.find_first_not_of("0123456789.") == std::string::npos)
                    event["app_version"] = version;
            } catch (const Json::exception&) {
                continue;
            }
            visit(event, time);
        }
    }
}

}

std::vector<AssistantDiagnosticTask> recentAssistantDiagnosticTasks()
{
    const auto since = juce::Time::getCurrentTime() - juce::RelativeTime::days(1);
    std::map<std::string, std::string> tasksByTrace;
    std::map<std::string, AssistantDiagnosticTask> byTrace;

    visitAssistantLogs([&](const Json& event, juce::Time time) {
        if (time < since) return;
        const auto trace = event.at("trace_id").get<std::string>();
        if (const auto id = taskId(event, "task_id"); !id.empty()) tasksByTrace[trace] = id;

        if (event.at("stage") != "action") return;
        const auto previous = byTrace.find(trace);
        if (previous != byTrace.end() && previous->second.time > time) return;
        const auto outcome = event.value("outcome", std::string());
        byTrace[trace] = { {}, event.at("action").get<std::string>(), outcome, event.value("result_kind", std::string()), time };
    });

    std::map<std::string, AssistantDiagnosticTask> recentByTask;
    for (auto& [trace, summary] : byTrace) {
        const auto id = tasksByTrace.find(trace);
        if (id == tasksByTrace.end()) continue;

        auto previous = recentByTask.find(id->second);
        if (previous != recentByTask.end() && previous->second.time > summary.time) continue;
        summary.id = id->second;
        recentByTask[id->second] = std::move(summary);
    }

    std::vector<AssistantDiagnosticTask> tasks;
    for (auto& [id, summary] : recentByTask) tasks.push_back(std::move(summary));
    std::ranges::sort(tasks, [](const auto& left, const auto& right) { return left.time > right.time; });
    return tasks;
}

bool exportAssistantDiagnostics(std::string_view task, const juce::File& destination)
{
    if (!uuid(task)) return false;
    const auto since = juce::Time::getCurrentTime() - juce::RelativeTime::days(7);
    std::set<std::string> traces;
    visitAssistantLogs([&](const Json& event, juce::Time time) {
        if (time >= since && taskId(event, "task_id") == task) traces.insert(event.at("trace_id").get<std::string>());
    });
    if (traces.empty()) return false;

    juce::TemporaryFile temporary(destination);
    bool wroteEvent = false;
    {
        juce::FileOutputStream output(temporary.getFile());
        if (output.failedToOpen()) throw std::runtime_error("Cannot open diagnostic export");

        visitAssistantLogs([&](const Json& event, juce::Time time) {
            if (time < since || !traces.contains(event.at("trace_id").get_ref<const std::string&>())) return;
            const auto row = event.dump() + "\n";
            if (!output.write(row.data(), row.size())) throw std::runtime_error("Cannot write diagnostic export");
            wroteEvent = true;
        });
        output.flush();
        if (output.getStatus().failed()) throw std::runtime_error("Cannot flush diagnostic export");
    }
    if (!wroteEvent) return false;
    if (!temporary.overwriteTargetFileWithTemporary()) throw std::runtime_error("Cannot save diagnostic export");
    return true;
}

AssistantTrace::AssistantTrace(const Json& request)
    : traceId_(juce::Uuid().toDashedString().toStdString()), workerSpanId_(juce::Uuid().toDashedString().toStdString()),
      uiSpanId_(juce::Uuid().toDashedString().toStdString()), taskId_(taskId(request, "taskId")),
      action_(request.at("action").get<std::string>())
{
    try {
        static const auto logger = std::make_shared<AssistantDiagnostics>();
        diagnostics_ = logger;
    } catch (const std::exception&) {
        juce::Logger::outputDebugString("Ayotbi cannot start AI diagnostics");
    }
}

void AssistantTrace::enqueue(Json event, const char* component) const
{
    if (!diagnostics_) return;
    event["schema_version"] = 1;
    event["event_id"] = juce::Uuid().toDashedString().toStdString();
    event["ts"] = timestamp();
    event["component"] = component;
    event["app_version"] = build::version;
    event["trace_id"] = traceId_;
    event["action"] = action_;
    if (!event.contains("task_id") && !taskId_.empty()) event["task_id"] = taskId_;
    if (!event.contains("span_id")) event["span_id"] = traceId_;
    if (!event.contains("parent_span_id") && event["span_id"] != traceId_)
        event["parent_span_id"] = std::string_view(component) == "worker" ? workerSpanId_ : traceId_;

    diagnostics_->push(event.dump());
}

void AssistantTrace::record(const char* stage, const char* phase, std::string_view outcome, std::string_view reason,
    std::optional<AssistantClock::time_point> started, std::string_view resultKind) const noexcept
{
    try {
        Json event = { { "stage", stage }, { "phase", phase } };
        if (std::string_view(stage) == "worker_process") event["span_id"] = workerSpanId_;
        if (std::string_view(stage) == "ui_dispatch") event["span_id"] = uiSpanId_;
        if (!outcome.empty()) event["outcome"] = outcome;
        if (!reason.empty()) event["error_code"] = reason;
        if (!resultKind.empty()) event["result_kind"] = resultKind;
        if (started) event["duration_ms"] = std::chrono::duration<double, std::milli>(AssistantClock::now() - *started).count();
        enqueue(std::move(event), "desktop");
    } catch (const std::exception&) {
        juce::Logger::outputDebugString("Ayotbi cannot queue AI diagnostics");
    }
}

void AssistantTrace::receive(std::string_view line) const noexcept
{
    if (!line.starts_with(workerPrefix) || line.size() > 2048 + workerPrefix.size()) return;
    try {
        const auto event = sanitizedEvent(Json::parse(line.substr(workerPrefix.size()), nullptr, false));
        if (!event.is_null()) enqueue(event, "worker");
    } catch (const std::exception&) {
        juce::Logger::outputDebugString("Ayotbi rejected an invalid AI diagnostic event");
    }
}

AssistantTrace AssistantTrace::withTask(const Json& response) const
{
    auto trace = *this;
    if (const auto id = taskId(response, "taskId"); !id.empty()) trace.taskId_ = id;
    return trace;
}

}
