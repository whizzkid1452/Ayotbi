#pragma once
#include "../audio-engine/audio-engine.h"
#include "project-history.h"
#include "../branch-sampler/branch-comparison.h"
#include "command-ledger.h"
#include "../assets/asset-store.h"
#include <map>
#include <vector>
#include <thread>
#include <optional>
#include "../project-package/project-package.h"
#include "../project-format/project-format.h"
#include "../project-format/project-provenance.h"

namespace ayotbi {
struct ProjectPackageWork;
struct AiPlanWork;
struct Reply {
  int status;
  juce::var body;
};
struct PreparedProjectAudio {
  PreparedSample sample;
  std::unique_ptr<PreparedSequence> sequence;
  juce::String error;
};
class BridgeSession {
public:
  BridgeSession(juce::File directory, juce::String allowedOrigin);
  ~BridgeSession();
  void startAudioDevice(const juce::String &outputDevice);
  Reply handle(const juce::String &method, const juce::String &path, const juce::String &origin,
               const juce::String &authorization, const juce::String &body);
  juce::var snapshot() const;
  Reply applyTrustedPlan(const juce::var &command, IntentEditSource source, const juce::String &originalBody = {});
  void pollPluginChanges();
  void rotatePairing();
  void revokeSession();
  void stopAudio() {
    engine->setPlaying(false);
  }
  juce::String pairingCode, origin, lastError;
  std::shared_ptr<AudioEngine> engine = std::make_shared<AudioEngine>();

private:
  Reply applyCommand(const juce::var &command);
  Reply applyBranchCommand(const juce::var &command);
  std::unique_ptr<BranchComparison> branchComparison;
  juce::String branchPreview;
  juce::String pendingBranchSelection;
  // 완료 기록 또는 거절 사유가 없을 때만 새 명령을 준비할 수 있다.
  std::optional<Reply> checkCommandContext(const juce::var &command, const juce::String &originalBody = {});
  void chooseFile(bool isPlugin, int track = -1);
  void chooseExportFile();
  AudioEngine::AssetResolver sequenceResolver() const;
  Reply startSequenceEdit(const juce::var &command, const juce::var &previous);
  void finishSequenceEdit(const juce::String &id, juce::int64 sourceRevision, const juce::var &previous,
                          std::shared_ptr<PreparedProjectAudio> prepared);
  void finishTrustedPlan(std::shared_ptr<AiPlanWork> work);
  void chooseProjectPackage(bool opening, bool portable = false);
  void startProjectPackageJob(const juce::File &file, bool opening, bool portable = false);
  void finishProjectPackageOpen(std::shared_ptr<ProjectPackageWork> work);
  juce::var projectFilesStatus;
  juce::String projectFilesKind = "backup";
  bool packageBusy = false;
  std::shared_ptr<std::atomic<bool>> packageCancelled = std::make_shared<std::atomic<bool>>(false);
  std::thread packageWorker;
  Reply startSampleEdit(const juce::var &command, const juce::var &previous);
  void finishSampleEdit(const juce::String &id, juce::int64 sourceRevision,
                        const juce::var &previous, const SampleEdits &edits,
                        SampleRenderResult rendered);
  Reply startCheckpointRestore(const juce::var &command, const juce::var &target,
                               const juce::var &previous, bool redo);
  void finishCheckpointRestore(const juce::String &id, juce::int64 sourceRevision,
                               const juce::var &target, const juce::var &previous,
                               bool redo, std::shared_ptr<PreparedProjectAudio> prepared);
  void startInitialAudioRestore();
  void finishInitialAudioRestore();
  bool projectRestoring = false;
  juce::var initialRestoreState;
  std::shared_ptr<PreparedProjectAudio> initialPreparedAudio;
  juce::String pendingSampleEditId;
  bool persist();
  void commitNativeEdit(const juce::var &previous);
  juce::var storedDocument(const juce::var &engineState = {}) const;
  juce::File directory;
  AssetStore assets;
  juce::String token;
  double pairingExpires = 0, sessionExpires = 0;
  int attempts = 0;
  juce::int64 revision = 0;
  juce::String projectId = "bridge-" + juce::Uuid().toString();
  std::map<juce::String, juce::var> results;
  std::map<juce::String, juce::String> commandBodies;
  size_t commandLedgerBytes = 0;
  ProjectHistory history;
  juce::var projectProvenance = emptyProjectProvenance();
  juce::var serializedHistory() const;
  bool restoreHistory(const juce::var &saved, bool legacy);
  bool restoreCheckpoint(const juce::var &target, const juce::var &previous);
  std::unique_ptr<juce::FileChooser> chooser;
  bool chooserOpen = false;
  juce::var exportStatus;
  std::shared_ptr<OfflineRenderJob> exportJob;
  std::thread exportWorker;
  bool storageWritable = true;
  juce::var lastPersistedState;
  bool deviceStarting = false;
  juce::var snapshotBeforeDeviceStart;
  std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);
};
Reply failure(int status, const juce::String &code, const juce::String &message);
bool isValidCommand(const juce::var &command);
bool validBranchOperation(const juce::var &operation);
} // namespace ayotbi
