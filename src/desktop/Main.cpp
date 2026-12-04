#include <ayotbi/BuildInfo.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include "Workspace.h"
#include "AyotbiLook.h"
#include "WorkspaceColours.h"
#if JUCE_MAC
#include "MacWindowAppearance.h"
#endif
#if defined(AYOTBI_MAC_UPDATES)
#include "MacUpdateChecks.h"
#endif
#if AYOTBI_DESKTOP_TESTING
#include "DesktopWorkflow.h"
#include "RecordingWorkflow.h"
#include "MixedRecordingWorkflow.h"
#include "MidiWorkflow.h"
#include "MidiStepWorkflow.h"
#include "MixerWorkflow.h"
#include "RoutingWorkflow.h"
#include "AutomationWorkflow.h"
#include "PdcWorkflow.h"
#include "RecoveryWorkflow.h"
#include "RenderWorkflow.h"
#include "SongWorkflow.h"
#include "ProductionWorkflow.h"
#include "VersionWorkflow.h"
#include "BranchWorkflow.h"
#include "VersionMergeWorkflow.h"
#include "UiSnapshot.h"
#include "SourceControlWorkflow.h"
#include <iostream>
#endif

namespace ayotbi {

class MainWindow final : public juce::DocumentWindow {
public:
    MainWindow(juce::File folder, bool demo, bool control, bool isolated)
        : DocumentWindow("Ayotbi", desktop::workspaceColours::background, allButtons)
    {
        setUsingNativeTitleBar(true);
        workspace_ = new desktop::Workspace(std::move(folder), demo, isolated);
        setContentOwned(workspace_, true);
        setResizable(true, true);
        setResizeLimits(1100, 620, 3840, 2160);
        centreWithSize(getWidth(), getHeight());
#if JUCE_MAC
        desktop::styleMacMainWindowTitleBar(*this);
#endif
        setVisible(true);

        if (control) {
            try {
                workspace_->startControl();
            } catch (const std::exception& error) {
                juce::Logger::writeToLog("Ayotbi CLI: " + juce::String::fromUTF8(error.what()));
            }
        }
#if defined(AYOTBI_MAC_UPDATES)
        if (!isolated) workspace_->setCheckForUpdates(desktop::startMacUpdateChecks());
#endif
    }

    void closeButtonPressed() override
    {
        if (workspace_->canClose()) { juce::JUCEApplication::getInstance()->quit(); return; }
        if (closing_) return;
        closing_ = true;
        const bool canSave = workspace_->canSave();
        auto choices = juce::MessageBoxOptions {}
            .withIconType(juce::MessageBoxIconType::WarningIcon).withTitle(juce::String::fromUTF8("프로젝트 닫기"))
            .withMessage(juce::String::fromUTF8("저장하지 않은 편집이나 진행 중인 작업이 있습니다."));
        if (canSave) choices = choices.withButton(juce::String::fromUTF8("저장"));
        choices = choices.withButton(juce::String::fromUTF8("저장하지 않고 닫기"))
            .withButton(juce::String::fromUTF8("돌아가기"));

        juce::AlertWindow::showAsync(choices, [safe = juce::Component::SafePointer(this), canSave](int button) {
            if (!safe) return;

            safe->closing_ = false;
            if (canSave && button == 1) {
                safe->workspace_->save([safe](const storage::SavedProjectSnapshot&) {
                    if (safe && safe->workspace_->canClose()) juce::JUCEApplication::getInstance()->quit();
                });
            } else if (button == (canSave ? 2 : 1)) {
                juce::JUCEApplication::getInstance()->quit();
            }
        });
    }
private:
    desktop::Workspace* workspace_ = nullptr;
    bool closing_ = false;
};

class Application final : public juce::JUCEApplication {
public:
    const juce::String getApplicationName() override { return "Ayotbi"; }
    const juce::String getApplicationVersion() override { return juce::String(build::version.data()); }
    bool moreThanOneInstanceAllowed() override
    {
        const auto args = getCommandLineParameters().trim();
#if AYOTBI_DESKTOP_TESTING
        if (juce::StringArray::fromTokens(args, true).contains("--control-test-instance")) return true;
#endif
        return args.startsWith("--smoke-test") || args.startsWith("--ui-snapshot") || args.contains("-workflow-test");
    }

    void anotherInstanceStarted(const juce::String&) override
    {
        if (mainWindow) mainWindow->toFront(true);
    }

    void initialise(const juce::String& commandLine) override
    {
        juce::LookAndFeel::setDefaultLookAndFeel(&look_);
#if AYOTBI_DESKTOP_TESTING
        if (commandLine.startsWith("--ui-snapshot ")) {
            const auto arguments = juce::StringArray::fromTokens(commandLine, true);
            if (arguments.size() != 2) { setApplicationReturnValue(2); quit(); return; }
            workflow_ = desktop::testing::startUiSnapshot(juce::File(arguments[1].unquoted()), [this](bool passed, juce::String report) {
                std::cout << report << '\n'; setApplicationReturnValue(passed ? 0 : 1); quit();
            }); return;
        }
        if (commandLine.trim() == "--source-control-workflow-test") {
            workflow_ = desktop::testing::startSourceControlWorkflow([this](bool passed, juce::String report) {
                std::cout << report << '\n'; setApplicationReturnValue(passed ? 0 : 1); quit();
            }); return;
        }
        if (commandLine.trim() == "--version-merge-workflow-test") {
            workflow_ = desktop::testing::startVersionMergeWorkflow([this](bool passed, juce::String report) {
                std::cout << report << '\n'; setApplicationReturnValue(passed ? 0 : 1); quit();
            }); return;
        }
        if (commandLine.trim() == "--branch-workflow-test") {
            workflow_ = desktop::testing::startBranchWorkflow([this](bool passed, juce::String report) {
                std::cout << report << '\n'; setApplicationReturnValue(passed ? 0 : 1); quit();
            }); return;
        }
        if (commandLine.trim() == "--version-workflow-test") {
            workflow_ = desktop::testing::startVersionWorkflow([this](bool passed, juce::String report) {
                std::cout << report << '\n'; setApplicationReturnValue(passed ? 0 : 1); quit();
            }); return;
        }
        if (commandLine.trim() == "--production-workflow-test") {
            workflow_ = desktop::testing::startProductionWorkflow([this](bool passed, juce::String report) {
                std::cout << report << '\n';
                setApplicationReturnValue(passed ? 0 : 1);
                quit();
            });
            return;
        }
        if (commandLine.trim() == "--song-workflow-test") {
            workflow_ = desktop::testing::startSongWorkflow([this](bool passed, juce::String report) {
                std::cout << report << '\n';
                setApplicationReturnValue(passed ? 0 : 1);
                quit();
            });
            return;
        }
        if (commandLine.startsWith("--render-workflow-test ") || commandLine.startsWith("--plugin-handoff-workflow-test ")) {
            const auto arguments = juce::StringArray::fromTokens(commandLine, true);
            if (arguments.size() != 2) { setApplicationReturnValue(2); quit(); return; }
            const auto start = arguments[0] == "--plugin-handoff-workflow-test" ? desktop::testing::startPluginHandoffWorkflow : desktop::testing::startRenderWorkflow;
            workflow_ = start(juce::File(arguments[1].unquoted()), [this](bool passed, juce::String report) {
                std::cout << report << '\n'; setApplicationReturnValue(passed ? 0 : 1); quit();
            }); return;
        }
        if (commandLine.trim() == "--recovery-workflow-test") {
            workflow_ = desktop::testing::startRecoveryWorkflow([this](bool passed, juce::String report) {
                std::cout << report << '\n'; setApplicationReturnValue(passed ? 0 : 1); quit();
            }); return;
        }
        if (commandLine.startsWith("--pdc-workflow-test ")) {
            const auto arguments = juce::StringArray::fromTokens(commandLine, true);
            if (arguments.size() != 2) { setApplicationReturnValue(2); quit(); return; }
            workflow_ = desktop::testing::startPdcWorkflow(juce::File(arguments[1].unquoted()), [this](bool passed, juce::String report) {
                std::cout << report << '\n'; setApplicationReturnValue(passed ? 0 : 1); quit();
            });
            return;
        }
        if (commandLine.startsWith("--automation-workflow-test ")) {
            const auto arguments = juce::StringArray::fromTokens(commandLine, true);
            if (arguments.size() != 2) { setApplicationReturnValue(2); quit(); return; }
            workflow_ = desktop::testing::startAutomationWorkflow(juce::File(arguments[1].unquoted()), [this](bool passed, juce::String report) {
                std::cout << report << '\n'; setApplicationReturnValue(passed ? 0 : 1); quit();
            });
            return;
        }
        if (commandLine.trim() == "--routing-workflow-test") {
            workflow_ = desktop::testing::startRoutingWorkflow([this](bool passed, juce::String report) {
                std::cout << report << '\n'; setApplicationReturnValue(passed ? 0 : 1); quit();
            });
            return;
        }
        if (commandLine.trim() == "--mixer-workflow-test") {
            workflow_ = desktop::testing::startMixerWorkflow([this](bool passed, juce::String report) {
                std::cout << report << '\n'; setApplicationReturnValue(passed ? 0 : 1); quit();
            });
            return;
        }
        if (commandLine.trim() == "--midi-step-workflow-test") {
            workflow_ = desktop::testing::startMidiStepWorkflow([this](bool passed, juce::String report) {
                std::cout << report << '\n';
                setApplicationReturnValue(passed ? 0 : 1);
                quit();
            });
            return;
        }
        if (commandLine.trim() == "--midi-workflow-test") {
            workflow_ = desktop::testing::startMidiWorkflow([this](bool passed, juce::String report) {
                std::cout << report << '\n'; setApplicationReturnValue(passed ? 0 : 1); quit();
            });
            return;
        }
        if (commandLine.trim() == "--mixed-recording-workflow-test") {
            workflow_ = desktop::testing::startMixedRecordingWorkflow([this](bool passed, juce::String report) {
                std::cout << report << '\n';
                setApplicationReturnValue(passed ? 0 : 1);
                quit();
            });
            return;
        }
        const auto recordingCountInTest = commandLine.trim() == "--recording-count-in-workflow-test";
        if (recordingCountInTest || commandLine.trim() == "--recording-workflow-test") {
            workflow_ = desktop::testing::startRecordingWorkflow([this](bool passed, juce::String report) {
                std::cout << report << '\n'; setApplicationReturnValue(passed ? 0 : 1); quit();
            }, recordingCountInTest);
            return;
        }
        if (commandLine.trim() == "--workflow-test") {
            workflow_ = desktop::testing::startWorkflow([this](bool passed, juce::String report) {
                std::cout << report << '\n';
                setApplicationReturnValue(passed ? 0 : 1);
                quit();
            });
            return;
        }
#endif
        if (commandLine.trim() == "--smoke-test") {
            // Exercise JUCE startup and the component lifecycle without opening audio devices.
            const auto scratch = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("ayotbi-startup-" + juce::Uuid().toString());
            {
                desktop::Workspace workspace(scratch);
                if (workspace.getWidth() != desktop::Workspace::defaultWidth || workspace.getHeight() != desktop::Workspace::defaultHeight) {
                    juce::Logger::writeToLog("Unexpected workspace size after desktop startup");
                    setApplicationReturnValue(1);
                }
            }
            scratch.deleteRecursively();
            quit();
            return;
        }

        auto arguments = juce::StringArray::fromTokens(commandLine, true);
        for (auto& argument : arguments) argument = argument.unquoted();
        auto folder = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("Ayotbi/Projects").getChildFile(juce::Uuid().toString());
        const auto workspaceIndex = arguments.indexOf("--workspace");
        if (workspaceIndex >= 0 && workspaceIndex + 1 < arguments.size()) folder = juce::File(arguments[workspaceIndex + 1]);
        bool isolated = false;
#if AYOTBI_DESKTOP_TESTING
        isolated = arguments.contains("--control-test-instance");
        if (isolated)
            desktop::Workspace::settingsFolder = folder.getParentDirectory().getChildFile("preferences").getFullPathName();
#endif
        mainWindow = std::make_unique<MainWindow>(folder, arguments.contains("--demo"), arguments.contains("--control"), isolated);
    }

    void shutdown() override {
#if AYOTBI_DESKTOP_TESTING
        workflow_.reset();
#endif
        mainWindow.reset();
        juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
    }
    void systemRequestedQuit() override { if (mainWindow) mainWindow->closeButtonPressed(); else quit(); }

private:
    desktop::AyotbiLook look_;
    std::unique_ptr<MainWindow> mainWindow;
#if AYOTBI_DESKTOP_TESTING
    std::unique_ptr<juce::Timer> workflow_;
#endif
};

}

START_JUCE_APPLICATION(ayotbi::Application)
