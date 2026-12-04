#include "AssistantPanel.h"

#include "AssistantDiagnostics.h"

#include "control/ControlWire.h"
#include "process/Command.h"
#include "storage/JuceFilePath.h"

#include <juce_cryptography/juce_cryptography.h>

#include <atomic>
#include <optional>

namespace ayotbi::desktop {
namespace {

using control::Json;

juce::String tr(const char* text) { return juce::String::fromUTF8(text); }

struct AssistantLaunch {
    juce::File node, entry, control, taskDb, controlDirectory;
    std::string session;
};

std::optional<AssistantLaunch> assistantLaunch(std::string session, const juce::File& controlDirectory, const juce::String& workspaceKey)
{
    const auto configuredFile = [](const juce::String& name, juce::File fallback = {}) {
        const auto path = juce::SystemStats::getEnvironmentVariable(name, {});
        if (path.isEmpty()) return fallback;

        return juce::File::isAbsolutePath(path) ? juce::File(path) : juce::File();
    };

    juce::File node, entry, control;
#if JUCE_MAC
    const auto contents = juce::File::getSpecialLocation(juce::File::currentExecutableFile)
        .getParentDirectory().getParentDirectory();
    node = contents.getChildFile("Helpers/ayotbi-node");
    entry = contents.getChildFile("Resources/ai-edit/dist/desktop.js");
    control = contents.getChildFile("Helpers/ayotbi-control");
#endif

    const auto folder = configuredFile("AYOTBI_ASSIST_TASK_DIR",
        juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Ayotbi/Assistant"));
    const auto filename = juce::SHA256(workspaceKey.toUTF8()).toHexString() + ".sqlite3";
    AssistantLaunch launch { configuredFile("AYOTBI_ASSIST_NODE", node), configuredFile("AYOTBI_ASSIST_ENTRY", entry),
        configuredFile("AYOTBI_ASSIST_CONTROL", control), folder.getChildFile(filename), controlDirectory, std::move(session) };
    if (!launch.node.existsAsFile() || !launch.entry.existsAsFile() || !launch.control.existsAsFile()) return std::nullopt;

    return launch;
}

Json assistantError(const char* message)
{
    return { { "kind", "error" }, { "message", message } };
}

bool isAssistantResponse(const Json& response)
{
    if (!response.is_object() || !response.contains("kind") || !response.at("kind").is_string()
        || !response.contains("message") || !response.at("message").is_string()) return false;

    const auto& kind = response.at("kind");
    if (kind == "choice") {
        if (!response.at("taskId").is_string() || !response.at("operationIndex").is_number_unsigned()
            || !response.at("options").is_array()) return false;

        return std::ranges::all_of(response.at("options"), [](const auto& option) {
            return option.at("label").is_string() && option.at("id").is_string();
        });
    }

    if (kind == "preview") return response.at("changes").is_array() && response.at("previewId").is_string() && response.at("taskId").is_string();
    if (kind == "applied") return response.at("receipt").is_object();

    return kind == "clarify" || kind == "unsupported" || kind == "reading" || kind == "no_change"
        || kind == "undone" || kind == "error" || kind == "idle" || kind == "cancelled" || kind == "unknown"
        || kind == "conflict" || kind == "updating";
}

const char* processFailure(const process::CommandResult& result)
{
    if (!result.started) return "worker_start_failed";
    if (result.timedOut) return "worker_timeout";
    if (result.outputLimited) return "worker_output_limit";
    if (result.controlFailed) return "worker_control_failed";
    return "worker_exit_failed";
}

Json runAssistant(const AssistantLaunch& launch, const Json& request, const std::atomic_bool& cancelled, const AssistantTrace& trace)
{
    const auto started = AssistantClock::now();
    trace.record("worker_process", "start");
    try {
        juce::TemporaryFile input(".json");
        control::writePrivateJson(input.getFile(), request);
        process::Command command;
        command.arguments = { launch.node.getFullPathName().toStdString(), launch.entry.getFullPathName().toStdString(),
            "--control", launch.control.getFullPathName().toStdString(), "--session", launch.session,
            "--task-db", launch.taskDb.getFullPathName().toStdString() };
        command.environment = process::currentEnvironment();
        command.environment["AYOTBI_ASSIST_DIAGNOSTICS"] = "1";
        if (launch.controlDirectory != juce::File())
            command.environment["AYOTBI_CONTROL_DIR"] = launch.controlDirectory.getFullPathName().toStdString();
        command.workingDirectory = storage::filePath(launch.entry.getParentDirectory());
        command.inputFile = storage::filePath(input.getFile());
        // The model call and local control calls have independent time limits.
        command.timeoutMs = 150000;
        command.outputLimitBytes = 1024 * 1024;
        command.cancelled = [&cancelled] { return cancelled.load(); };

        std::string line;
        bool oversize = false;
        const auto observeStderr = [&](std::string_view chunk) {
            while (!chunk.empty()) {
                const auto end = chunk.find('\n');
                const auto size = end == std::string_view::npos ? chunk.size() : end;
                if (!oversize && line.size() + size <= 2080) line.append(chunk.substr(0, size));
                else oversize = true;
                if (end == std::string_view::npos) return;
                if (!oversize) trace.receive(line);
                line.clear();
                oversize = false;
                chunk.remove_prefix(size + 1);
            }
        };

        const auto result = process::run(command, observeStderr);
        if (result.cancelled) {
            trace.record("worker_process", "end", "cancelled", {}, started);
            return { { "kind", "cancelled" }, { "message", "요청을 취소했습니다." } };
        }
        if (!result.succeeded()) {
            trace.record("worker_process", "end", "error", processFailure(result), started);
            return assistantError("편집 보조 프로세스의 응답을 받지 못했습니다. 곡의 현재 상태와 실행 설정을 확인해주세요.");
        }

        const auto response = Json::parse(result.output, nullptr, false);
        if (!isAssistantResponse(response)) {
            trace.record("worker_process", "end", "error", "worker_invalid_response", started);
            return assistantError("편집 보조의 응답을 읽을 수 없습니다.");
        }

        trace.withTask(response).record("worker_process", "end", "ok", {}, started);
        return response;
    } catch (const std::exception&) {
        trace.record("worker_process", "end", "error", "worker_failed", started);
        return assistantError("편집 보조 요청을 처리할 수 없습니다. 실행 설정을 확인해주세요.");
    }
}

std::string_view assistantOutcome(std::string_view kind)
{
    if (kind == "cancelled" || kind == "unknown" || kind == "error") return kind;
    return "ok";
}

class AssistantPanel final : public juce::Component, private juce::Timer {
public:
    AssistantPanel(std::optional<AssistantLaunch> launch, std::uint64_t revision, std::function<Json()> readContext,
        std::function<void(const juce::String&)> searchSplice)
        : launch_(std::move(launch)), readContext_(std::move(readContext)), searchSplice_(std::move(searchSplice)), currentRevision_(std::to_string(revision))
    {
        setTitle(tr("AI 편집"));
        setComponentID("ai-chat-panel");
        getProperties().set("detailFlexible", true);
        setSize(620, 285);
        for (juce::Component* child : std::initializer_list<juce::Component*> {
                &guidance_, &input_, &model_, &splice_, &inspect_, &options_, &output_, &apply_, &cancel_, &undo_ })
            addAndMakeVisible(child);

        guidance_.setText(launch_ ? tr("요청 문장을 선택한 모델에 보냅니다. 곡 읽기와 편집은 이 기기에서 처리합니다.")
            : tr("Splice 추천은 요청 문장과 곡의 BPM·조성을 Splice에 보냅니다."), juce::dontSendNotification);
        input_.setTitle(tr("한국어 편집 요청"));
        input_.setComponentID("ai-edit-input");
        input_.setInputRestrictions(1000);
        input_.setTextToShowWhenEmpty(launch_ ? tr("선택한 트랙을 3dB 내려줘") : tr("예: 이 곡에 어울리는 셰이커 루프"), juce::Colour(0xffa2a7b5));
        input_.onReturnKey = [this] { inspect(); };
        input_.onTextChange = [this] {
            if (liveTask()) {
                stopTimer();
                editingRequest_ = true;
                output_.clear();
            }
            refresh();
        };

        output_.setTitle(tr("편집 결과와 미리보기"));
        output_.setComponentID("ai-edit-output");
        output_.setMultiLine(true);
        output_.setReadOnly(true);
        options_.setTitle(tr("편집할 대상"));
        options_.setTextWhenNothingSelected(tr("편집할 대상을 선택하세요"));
        options_.onChange = [this] { refresh(); };

        model_.setTitle(tr("AI 모델"));
        model_.setComponentID("ai-edit-model");
        model_.addItem("Auto (Qwen)", 1);
        model_.addItem("GPT", 2);
        model_.addItem("Claude", 3);
        model_.setSelectedId(1, juce::dontSendNotification);
        model_.onChange = [this] {
            const bool recoverableError = !editingRequest_ && kind() == "error" && view_.contains("taskId");
            if (liveTask() || recoverableError) start({ { "action", "model" }, { "taskId", taskId_ }, { "model", selectedModel() } });
        };

        splice_.setTooltip(tr("곡의 템포와 조성을 함께 보내 Splice 샘플을 검색합니다."));
        splice_.onClick = [this] { if (searchSplice_) searchSplice_(input_.getText().trim()); };
        inspect_.onClick = [this] { inspect(); };
        apply_.onClick = [this] {
            if (kind() == "conflict") resolveConflict(true);
            else start({ { "action", "apply" }, { "taskId", taskId_ }, { "previewId", view_.at("previewId") } });
        };
        undo_.onClick = [this] { start({ { "action", "undo" }, { "taskId", taskId_ } }); };
        cancel_.onClick = [this] {
            if (operation_) {
                if (cancellable_) {
                    cancelRequested_ = true;
                    operation_->store(true);
                }
                refresh();
                return;
            }

            if (kind() == "conflict") resolveConflict(false);
            else if (liveTask()) start({ { "action", "cancel" }, { "taskId", taskId_ } });
        };

        output_.setText(launch_ ? tr("트랙이나 오디오 클립의 게인을 조회하거나 편집을 미리 보세요.")
            : tr("Splice 추천을 사용할 수 있습니다. 트랙이나 클립을 편집하려면 AI 편집 실행 환경을 설정한 뒤 앱을 다시 열어주세요."), false);
        refresh();
        if (launch_) start({ { "action", "restore" } });
    }

    ~AssistantPanel() override
    {
        stopTimer();
        if (operation_ && cancellable_) operation_->store(true);
    }

    void projectChanged(std::uint64_t revision)
    {
        auto nextRevision = std::to_string(revision);
        if (currentRevision_ == nextRevision) return;

        currentRevision_ = std::move(nextRevision);
        if (liveTask() || kind() == "applied") refresh();
        if (!operation_ && liveTask()) scheduleRefresh();
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(10);
        guidance_.setBounds(area.removeFromTop(54));
        area.removeFromTop(4);

        auto requestActions = area.removeFromBottom(30);
        inspect_.setBounds(requestActions.removeFromRight(100));
        requestActions.removeFromRight(6);
        if (searchSplice_) {
            splice_.setBounds(requestActions.removeFromRight(104));
            requestActions.removeFromRight(6);
        }
        model_.setBounds(requestActions);
        area.removeFromBottom(6);
        input_.setBounds(area.removeFromBottom(30));
        area.removeFromBottom(10);

        auto actions = area.removeFromBottom(30);
        const auto actionWidth = (actions.getWidth() - 12) / 3;
        apply_.setBounds(actions.removeFromLeft(actionWidth));
        actions.removeFromLeft(6);
        cancel_.setBounds(actions.removeFromLeft(actionWidth));
        actions.removeFromLeft(6);
        undo_.setBounds(actions);
        if (options_.isVisible()) {
            area.removeFromBottom(6);
            options_.setBounds(area.removeFromBottom(28));
        }
        output_.setBounds(area.withTrimmedBottom(6));
    }

private:
    std::string kind() const { return view_.value("kind", std::string()); }

    std::string selectedModel() const
    {
        switch (model_.getSelectedId()) {
            case 2: return "gpt";
            case 3: return "claude";
            default: return "auto";
        }
    }

    bool liveTask() const
    {
        const auto state = kind();
        return !editingRequest_ && !taskId_.empty() && (state == "preview" || state == "choice" || state == "conflict" || state == "updating");
    }

    void scheduleRefresh()
    {
        if (liveTask()) {
            output_.setText(tr("곡의 변경을 확인하고 미리보기를 갱신합니다…"), false);
            // Wait for a continuous fader gesture to settle before rebuilding its preview.
            startTimer(180);
        }
    }

    void timerCallback() override
    {
        stopTimer();
        if (!operation_ && liveTask()) start({ { "action", "refresh" }, { "taskId", taskId_ } });
    }

    void resolveConflict(bool overwrite)
    {
        start({ { "action", "resolve" }, { "taskId", taskId_ }, { "revision", view_.at("revision") }, { "override", overwrite } });
    }

    void inspect()
    {
        if (operation_ || !launch_) return;

        if (!editingRequest_ && kind() == "choice") {
            const auto index = options_.getSelectedItemIndex();
            if (index < 0) return;

            const auto& target = view_.at("options").at(static_cast<std::size_t>(index));
            start({ { "action", "choose" }, { "taskId", taskId_ }, { "targetId", target.at("id") },
                { "operationIndex", view_.at("operationIndex") } });
            return;
        }

        if (input_.getText().trim().isNotEmpty()) {
            editingRequest_ = false;
            taskId_ = juce::Uuid().toDashedString().toStdString();
            start({ { "action", "inspect" }, { "taskId", taskId_ }, { "model", selectedModel() },
                { "text", input_.getText().toStdString() }, { "baseline", readContext_() } });
        }
    }

    void refresh()
    {
        const auto state = kind();
        const auto choosing = !editingRequest_ && state == "choice";
        const auto fresh = view_.value("revision", std::string()) == currentRevision_;
        const auto previewing = state == "preview" && view_.contains("changes") && !view_.at("changes").empty();
        const auto idle = launch_.has_value() && !operation_;
        splice_.setVisible(static_cast<bool>(searchSplice_));
        splice_.setEnabled(!operation_ && input_.getText().trim().isNotEmpty());
        input_.setEnabled(!operation_ && (launch_.has_value() || searchSplice_));
        model_.setEnabled(idle);
        inspect_.setButtonText(choosing ? tr("대상 확인") : tr("미리보기"));
        inspect_.setEnabled(idle && (choosing ? fresh && options_.getSelectedId() != 0 : input_.getText().trim().isNotEmpty()));
        options_.setVisible(choosing);
        options_.setEnabled(idle);
        const bool conflict = state == "conflict" && !editingRequest_;
        apply_.setButtonText(conflict ? tr("다시 조정") : tr("적용"));
        cancel_.setButtonText(conflict ? tr("직접 수정 유지") : tr("취소"));
        apply_.setEnabled(idle && (previewing || conflict) && fresh && !editingRequest_);
        cancel_.setEnabled(operation_ ? cancellable_ && !operation_->load() : liveTask());
        const bool canUndo = state == "applied" && view_.at("receipt").value("revision", std::string()) == currentRevision_;
        undo_.setEnabled(idle && canUndo);
        resized();
    }

    void start(Json request)
    {
        if (!launch_ || operation_) return;

        stopTimer();
        const auto action = request.at("action").get<std::string>();
        const auto started = AssistantClock::now();
        const AssistantTrace trace(request);
        trace.record("action", "start");
        cancellable_ = action == "inspect" || action == "choose" || action == "refresh" || action == "model" || action == "resolve";
        cancelRequested_ = false;
        const auto launch = *launch_;
        const auto cancelled = std::make_shared<std::atomic_bool>(false);
        operation_ = cancelled;
        const bool mutatesProject = action == "apply" || action == "undo";
        output_.setText(tr(mutatesProject ? "곡에 변경을 반영하고 있습니다…" : "AI 작업을 확인하고 있습니다…"), false);
        refresh();

        const auto safe = juce::Component::SafePointer(this);
        if (juce::Thread::launch([safe, launch, workerRequest = std::move(request), cancelled, trace, started] {
            auto response = runAssistant(launch, workerRequest, *cancelled, trace);
            const auto finishedTrace = trace.withTask(response);
            const auto dispatched = AssistantClock::now();
            finishedTrace.record("ui_dispatch", "start");
            if (!juce::MessageManager::callAsync([safe, workerResponse = std::move(response), finishedTrace, started, dispatched]() mutable {
                if (!safe) {
                    finishedTrace.record("ui_dispatch", "end", "cancelled", "panel_closed", dispatched);
                    finishedTrace.record("action", "end", "cancelled", "panel_closed", started);
                    return;
                }

                safe->operation_.reset();
                if (safe->cancelRequested_ && !safe->taskId_.empty()) {
                    finishedTrace.record("ui_dispatch", "end", "cancelled", {}, dispatched);
                    finishedTrace.record("action", "end", "cancelled", {}, started);
                    safe->start({ { "action", "cancel" }, { "taskId", safe->taskId_ } });
                    return;
                }

                const auto kind = workerResponse.at("kind").get<std::string>();
                safe->show(std::move(workerResponse));
                finishedTrace.record("ui_dispatch", "end", "ok", {}, dispatched);
                finishedTrace.record("action", "end", assistantOutcome(kind), {}, started, kind);
            })) {
                finishedTrace.record("ui_dispatch", "end", "error", "ui_dispatch_failed", dispatched);
                finishedTrace.record("action", "end", "error", "ui_dispatch_failed", started);
            }
        })) return;

        operation_.reset();
        show(assistantError("편집 보조 작업을 시작할 수 없습니다."));
        trace.record("action", "end", "error", "worker_thread_failed", started);
    }

    void show(Json response)
    {
        view_ = std::move(response);
        if (view_.contains("taskId")) taskId_ = view_.at("taskId").get<std::string>();
        if (view_.contains("text")) input_.setText(juce::String::fromUTF8(view_.at("text").get_ref<const std::string&>().c_str()), false);
        const auto model = view_.value("model", std::string());
        if (!model.empty()) model_.setSelectedId(model == "gpt" ? 2 : model == "claude" ? 3 : 1, juce::dontSendNotification);
        options_.clear(juce::dontSendNotification);
        if (kind() == "choice") {
            int id = 0;
            for (const auto& option : view_.at("options"))
                options_.addItem(tr(option.at("label").get_ref<const std::string&>().c_str()), ++id);
        }

        output_.setText(tr(view_.at("message").get_ref<const std::string&>().c_str()), false);
        refresh();
        if (liveTask() && view_.value("revision", std::string()) != currentRevision_) scheduleRefresh();
    }

    std::optional<AssistantLaunch> launch_;
    std::function<Json()> readContext_;
    std::function<void(const juce::String&)> searchSplice_;
    std::shared_ptr<std::atomic_bool> operation_;
    bool cancellable_ = false, cancelRequested_ = false, editingRequest_ = false;
    std::string currentRevision_, taskId_;
    Json view_ = Json::object();
    juce::Label guidance_;
    juce::TextEditor input_, output_;
    juce::ComboBox model_, options_;
    juce::TextButton splice_ { tr("Splice 추천") };
    juce::TextButton inspect_ { tr("미리보기") }, apply_ { tr("적용") }, cancel_ { tr("취소") }, undo_ { tr("실행 취소") };
};

}

std::unique_ptr<juce::Component> makeAssistantPanel(std::string session, const juce::File& controlDirectory, const juce::String& workspaceKey,
    std::uint64_t revision, std::function<Json()> readContext, std::function<void(const juce::String&)> searchSplice)
{
    return std::make_unique<AssistantPanel>(assistantLaunch(std::move(session), controlDirectory, workspaceKey), revision, std::move(readContext), std::move(searchSplice));
}

void assistantProjectChanged(juce::Component* panel, std::uint64_t revision)
{
    if (auto* assistant = dynamic_cast<AssistantPanel*>(panel)) assistant->projectChanged(revision);
}

}
