#pragma once
#include "../audio-engine/audio-engine.h"
#include <map>
#include <vector>

namespace ayotbi {
struct Reply {
  int status;
  juce::var body;
};
class BridgeSession {
public:
  BridgeSession(juce::File directory, juce::String allowedOrigin, bool useDevice);
  Reply handle(const juce::String &method, const juce::String &path, const juce::String &origin,
               const juce::String &authorization, const juce::String &body);
  juce::var snapshot() const;
  void pollPluginChanges();
  void rotatePairing();
  void revokeSession();
  void stopAudio() {
    engine.setPlaying(false);
  }
  juce::String pairingCode, origin, lastError;
  AudioEngine engine;

private:
  Reply applyCommand(const juce::var &command);
  void chooseFile(bool isPlugin);
  bool persist();
  void commitNativeEdit(const juce::var &previous);
  juce::var storedDocument() const;
  juce::File directory;
  juce::String token;
  double pairingExpires = 0, sessionExpires = 0;
  int attempts = 0;
  juce::int64 revision = 0;
  std::map<juce::String, juce::var> results;
  std::map<juce::String, juce::String> commandBodies;
  std::vector<juce::var> undo;
  std::unique_ptr<juce::FileChooser> chooser;
  bool chooserOpen = false;
  bool storageWritable = true;
  juce::var lastPersistedState;
};
Reply failure(int status, const juce::String &code, const juce::String &message);
bool isValidCommand(const juce::var &command);
} // namespace ayotbi
