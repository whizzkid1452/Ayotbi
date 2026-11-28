#include "AssistantPanel.h"

#include "control/ControlWire.h"
#include "process/Command.h"
#include "storage/JuceFilePath.h"

#include <atomic>
#include <optional>

namespace ayotbi::desktop {
namespace {

using control::Json;

juce::String tr(const char* text) { return juce::String::fromUTF8(text); }

struct AssistantLaunch {
    juce::File node, entry, control;
    std::string session;
};

std::optional<AssistantLaunch> assistantLaunch(std::string session)
{
    const auto configuredFile = [](const juce::String& name, juce::File fallback = {}) {
        const auto path = juce::SystemStats::getEnvironmentVariable(name, {});
        if (path.isEmpty()) return fallback;

        return juce::File::isAbsolutePath(path) ? juce::File(path) : juce::File();
    };

    juce::File entry, control;
#if JUCE_MAC
    const auto contents = juce::File::getSpecialLocation(juce::File::currentExecutableFile)
        .getParentDirectory().getParentDirectory();
    entry = contents.getChildFile("Resources/ai-edit/dist/desktop.js");
    control = contents.getChildFile("Helpers/ayotbi-control");
#endif

    AssistantLaunch launch { configuredFile("AYOTBI_ASSIST_NODE"), configuredFile("AYOTBI_ASSIST_ENTRY", entry),
        configuredFile("AYOTBI_ASSIST_CONTROL", control), std::move(session) };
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
        if (!response.at("choice").is_object() || !response.at("operationIndex").is_number_unsigned()
            || !response.at("options").is_array()) return false;

        return std::ranges::all_of(response.at("options"), [](const auto& option) {
            return option.at("label").is_string() && option.at("id").is_string();
        });
    }

    if (kind == "preview") return response.at("changes").is_array() && response.at("approval").is_object();
    if (kind == "applied") return response.at("receipt").is_object();

    return kind == "clarify" || kind == "unsupported" || kind == "reading" || kind == "no_change"
        || kind == "undone" || kind == "error";
}

Json runAssistant(const AssistantLaunch& launch, const Json& request, const std::atomic_bool& cancelled)
{
    try {
        juce::TemporaryFile input(".json");
        control::writePrivateJson(input.getFile(), request);
        process::Command command;
        command.arguments = { launch.node.getFullPathName().toStdString(), launch.entry.getFullPathName().toStdString(),
            "--control", launch.control.getFullPathName().toStdString(), "--session", launch.session };
        command.environment = process::currentEnvironment();
        command.workingDirectory = storage::filePath(launch.entry.getParentDirectory());
        command.inputFile = storage::filePath(input.getFile());
        // The model call and local control calls have independent time limits.
        command.timeoutMs = 150000;
        command.outputLimitBytes = 1024 * 1024;
        command.cancelled = [&cancelled] { return cancelled.load(); };

        const auto result = process::run(command);
        if (result.cancelled) return { { "kind", "cancelled" }, { "message", "요청을 취소했습니다." } };
        if (!result.succeeded()) return assistantError("편집 보조 프로세스의 응답을 받지 못했습니다. 곡의 현재 상태와 실행 설정을 확인해주세요.");

        const auto response = Json::parse(result.output);
        if (!isAssistantResponse(response))
            return assistantError("편집 보조의 응답을 읽을 수 없습니다.");

        return response;
    } catch (const std::exception&) {
        return assistantError("편집 보조 요청을 처리할 수 없습니다. 실행 설정을 확인해주세요.");
    }
}

class AssistantPanel final : public juce::Component {
public:
    explicit AssistantPanel(std::optional<AssistantLaunch> launch)
        : launch_(std::move(launch))
    {
        setTitle(tr("AI 편집"));
        setComponentID("ai-chat-panel");
        getProperties().set("detailFlexible", true);
        setSize(620, 285);
        for (juce::Component* child : std::initializer_list<juce::Component*> {
                &guidance_, &input_, &inspect_, &options_, &output_, &apply_, &cancel_, &undo_ })
            addAndMakeVisible(child);

        guidance_.setText(tr("요청 문장을 OpenAI에 보냅니다. 곡 읽기와 편집은 이 기기에서 처리합니다."), juce::dontSendNotification);
        input_.setTitle(tr("한국어 편집 요청"));
        input_.setComponentID("ai-edit-input");
        input_.setInputRestrictions(1000);
        input_.setTextToShowWhenEmpty(tr("선택한 트랙을 3dB 내려줘"), juce::Colour(0xffa2a7b5));
        input_.onReturnKey = [this] { inspect(); };
        input_.onTextChange = [this] {
            if (kind() == "choice" || kind() == "preview") {
                view_ = Json::object();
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

        inspect_.onClick = [this] { inspect(); };
        apply_.onClick = [this] { start({ { "action", "apply" }, { "approval", view_.at("approval") } }); };
        undo_.onClick = [this] { start({ { "action", "undo" }, { "receipt", view_.at("receipt") } }); };
        cancel_.onClick = [this] {
            if (operation_) {
                if (cancellable_) operation_->store(true);
                refresh();
                return;
            }

            show({ { "kind", "cancelled" }, { "message", "미리보기를 취소했습니다." } });
        };

        output_.setText(launch_ ? tr("트랙이나 오디오 클립의 게인을 조회하거나 편집을 미리 보세요.")
            : tr("AI 편집 실행 경로를 설정한 뒤 앱을 다시 열어주세요. tools/ai-edit/README.md에서 설정을 확인할 수 있습니다."), false);
        refresh();
    }

    ~AssistantPanel() override
    {
        if (operation_ && cancellable_) operation_->store(true);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(10);
        guidance_.setBounds(area.removeFromTop(54));
        area.removeFromTop(4);

        auto request = area.removeFromBottom(30);
        inspect_.setBounds(request.removeFromRight(100));
        input_.setBounds(request.withTrimmedRight(6));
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

    void inspect()
    {
        if (operation_ || !launch_) return;

        if (kind() == "choice") {
            const auto index = options_.getSelectedItemIndex();
            if (index < 0) return;

            const auto& target = view_.at("options").at(static_cast<std::size_t>(index));
            start({ { "action", "choose" }, { "choice", view_.at("choice") }, { "targetId", target.at("id") },
                { "operationIndex", view_.at("operationIndex") } });
            return;
        }

        if (input_.getText().trim().isNotEmpty())
            start({ { "action", "inspect" }, { "text", input_.getText().toStdString() } });
    }

    void refresh()
    {
        const auto state = kind();
        const auto choosing = state == "choice";
        const auto previewing = state == "preview" && view_.contains("changes") && !view_.at("changes").empty();
        const auto idle = launch_.has_value() && !operation_;
        input_.setEnabled(idle);
        inspect_.setButtonText(choosing ? tr("대상 확인") : tr("미리보기"));
        inspect_.setEnabled(idle && (choosing ? options_.getSelectedId() != 0 : input_.getText().trim().isNotEmpty()));
        options_.setVisible(choosing);
        options_.setEnabled(idle);
        apply_.setEnabled(idle && previewing);
        cancel_.setEnabled(operation_ ? cancellable_ && !operation_->load() : choosing || previewing);
        undo_.setEnabled(idle && state == "applied");
        resized();
    }

    void start(Json request)
    {
        if (!launch_ || operation_) return;

        const auto action = request.at("action").get<std::string>();
        cancellable_ = action == "inspect" || action == "choose";
        const auto launch = *launch_;
        const auto cancelled = std::make_shared<std::atomic_bool>(false);
        operation_ = cancelled;
        output_.setText(tr(cancellable_ ? "요청을 확인하고 있습니다…" : "곡에 변경을 반영하고 있습니다…"), false);
        refresh();

        const auto safe = juce::Component::SafePointer(this);
        if (juce::Thread::launch([safe, launch, request = std::move(request), cancelled] {
            auto response = runAssistant(launch, request, *cancelled);
            juce::MessageManager::callAsync([safe, cancelled, response = std::move(response)]() mutable {
                if (!safe) return;

                safe->operation_.reset();
                if (cancelled->load())
                    safe->show({ { "kind", "cancelled" }, { "message", "요청을 취소했습니다." } });
                else
                    safe->show(std::move(response));
            });
        })) return;

        operation_.reset();
        show(assistantError("편집 보조 작업을 시작할 수 없습니다."));
    }

    void show(Json response)
    {
        view_ = std::move(response);
        options_.clear(juce::dontSendNotification);
        if (kind() == "choice") {
            int id = 0;
            for (const auto& option : view_.at("options"))
                options_.addItem(tr(option.at("label").get_ref<const std::string&>().c_str()), ++id);
        }

        output_.setText(tr(view_.at("message").get_ref<const std::string&>().c_str()), false);
        refresh();
    }

    std::optional<AssistantLaunch> launch_;
    std::shared_ptr<std::atomic_bool> operation_;
    bool cancellable_ = false;
    Json view_ = Json::object();
    juce::Label guidance_;
    juce::TextEditor input_, output_;
    juce::ComboBox options_;
    juce::TextButton inspect_ { tr("미리보기") }, apply_ { tr("적용") }, cancel_ { tr("취소") }, undo_ { tr("실행 취소") };
};

}

std::unique_ptr<juce::Component> makeAssistantPanel(std::string session)
{
    return std::make_unique<AssistantPanel>(assistantLaunch(std::move(session)));
}

}
