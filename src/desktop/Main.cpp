#include <ayotbi/BuildInfo.h>
#include <juce_gui_basics/juce_gui_basics.h>

namespace ayotbi {

class Workspace final : public juce::Component {
public:
    Workspace() { setSize(1100, 720); }

    void paint(juce::Graphics& graphics) override
    {
        graphics.fillAll(juce::Colour(0xff14171c));
        graphics.setColour(juce::Colour(0xffeef2f6));
        graphics.setFont(juce::FontOptions(36.0f));
        graphics.drawText("Ayotbi", getLocalBounds().reduced(36).removeFromTop(60),
                          juce::Justification::centredLeft);
    }
};

class MainWindow final : public juce::DocumentWindow {
public:
    MainWindow()
        : DocumentWindow("Ayotbi", juce::Colour(0xff14171c), allButtons)
    {
        setUsingNativeTitleBar(true);
        setContentOwned(new Workspace(), true);
        setResizable(true, true);
        centreWithSize(getWidth(), getHeight());
        setVisible(true);
    }

    void closeButtonPressed() override
    {
        juce::JUCEApplication::getInstance()->systemRequestedQuit();
    }
};

class Application final : public juce::JUCEApplication {
public:
    const juce::String getApplicationName() override { return "Ayotbi"; }
    const juce::String getApplicationVersion() override { return juce::String(build::version.data()); }
    bool moreThanOneInstanceAllowed() override { return true; }

    void initialise(const juce::String& commandLine) override
    {
        if (commandLine.trim() == "--smoke-test") {
            // Exercise JUCE startup and the component lifecycle without opening audio devices.
            Workspace workspace;
            if (workspace.getWidth() != 1100 || workspace.getHeight() != 720)
                setApplicationReturnValue(1);
            quit();
            return;
        }

        mainWindow = std::make_unique<MainWindow>();
    }

    void shutdown() override { mainWindow.reset(); }
    void systemRequestedQuit() override { quit(); }

private:
    std::unique_ptr<MainWindow> mainWindow;
};

}

START_JUCE_APPLICATION(ayotbi::Application)

