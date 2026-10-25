#include "bridge-http-server.h"

namespace ayotbi {
class BridgeWindow final : public juce::DocumentWindow, private juce::Timer {
public:
  explicit BridgeWindow(BridgeSession &state)
      : DocumentWindow("Ayotbi Audio Bridge", juce::Colour(0xff141820), closeButton),
        session(state) {
    setUsingNativeTitleBar(true);
    auto *content = new juce::Component();
    content->setSize(620, 340);
    status.setBounds(24, 20, 572, 200);
    status.setFont(juce::FontOptions(19.0f));
    content->addAndMakeVisible(status);
    revoke.setButtonText(juce::String::fromUTF8("연결 해제 · 코드 재발급"));
    revoke.setBounds(220, 240, 180, 48);
    revoke.onClick = [this] {
      session.revokeSession();
      update();
    };
    content->addAndMakeVisible(revoke);
    stop.setButtonText(juce::String::fromUTF8("재생 정지"));
    stop.setBounds(416, 240, 180, 48);
    stop.onClick = [this] { session.stopAudio(); };
    content->addAndMakeVisible(stop);
    showCode.setButtonText(juce::String::fromUTF8("연결 코드 표시"));
    showCode.setBounds(24, 240, 180, 48);
    showCode.onClick = [this] {
      codeVisible = !codeVisible;
      update();
    };
    content->addAndMakeVisible(showCode);
    setContentOwned(content, true);
    centreWithSize(620, 340);
    setVisible(true);
    startTimer(250);
    update();
  }
  void closeButtonPressed() override {
    juce::JUCEApplication::getInstance()->systemRequestedQuit();
  }

private:
  void timerCallback() override {
    session.pollPluginChanges();
    update();
  }
  void update() {
    const auto snapshot = session.snapshot();
    status.setText(juce::String::fromUTF8("Ayotbi · Phase 0\n허용 사이트: ") + session.origin +
                       juce::String::fromUTF8("\n연결 코드: ") +
                       (codeVisible ? session.pairingCode : juce::String::fromUTF8("••••••••")) +
                       juce::String::fromUTF8(" (5분 · 1회 사용)\n") +
                       snapshot["audioDevice"].toString() + "\n" + snapshot["lastError"].toString(),
                   juce::dontSendNotification);
  }
  BridgeSession &session;
  juce::Label status;
  juce::TextButton revoke, stop, showCode;
  bool codeVisible = false;
};

class BridgeApplication final : public juce::JUCEApplication {
public:
  const juce::String getApplicationName() override {
    return "Ayotbi Bridge";
  }
  const juce::String getApplicationVersion() override {
    return "0.1.0";
  }
  bool moreThanOneInstanceAllowed() override {
    return false;
  }
  void initialise(const juce::String &arguments) override {
    juce::StringArray args;
    args.addTokens(arguments, true);
    args.removeEmptyStrings();
    auto option = [&args](const juce::String &name, const juce::String &fallback) {
      const auto index = args.indexOf(name);
      return index >= 0 && index + 1 < args.size() ? args[index + 1].unquoted() : fallback;
    };
    if (args.contains("--verify-plugin") || args.contains("--verify-track-plugins")) {
      AudioEngine engine;
      const auto result = args.contains("--verify-track-plugins")
          ? engine.verifyTrackPlugins(juce::File(option("--verify-track-plugins", "")))
          : engine.verifyPlugin(juce::File(option("--verify-plugin", "")));
      const auto report = option("--report", "");
      if (report.isNotEmpty())
        juce::File(report).replaceWithText(juce::JSON::toString(result));
      setApplicationReturnValue(static_cast<bool>(result["ok"]) ? 0 : 1);
      quit();
      return;
    }
    auto directory = juce::File(option(
        "--state-dir", juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                           .getChildFile("Ayotbi/phase0")
                           .getFullPathName()));
    const auto origin = option("--origin", "http://localhost:5173");
    if ((!origin.startsWith("https://") && origin != "http://localhost:5173") ||
        origin.endsWithChar('/')) {
      setApplicationReturnValue(2);
      quit();
      return;
    }
    session = std::make_unique<BridgeSession>(directory, origin);
    server = std::make_unique<BridgeHttpServer>(*session);
    if (!server->start()) {
      setApplicationReturnValue(3);
      quit();
      return;
    }
    window = std::make_unique<BridgeWindow>(*session);
    if (args.contains("--no-window"))
      window->setVisible(false);
    if (!args.contains("--no-audio-device"))
      session->startAudioDevice(option("--output-device", ""));
  }
  void shutdown() override {
    server.reset();
    window.reset();
    session.reset();
  }

private:
  std::unique_ptr<BridgeSession> session;
  std::unique_ptr<BridgeHttpServer> server;
  std::unique_ptr<BridgeWindow> window;
};
} // namespace ayotbi
START_JUCE_APPLICATION(ayotbi::BridgeApplication)
