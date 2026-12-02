#pragma once

#include "project/ClipSelection.h"
#include "project/TimeGrid.h"
#include "AudioImport.h"
#include "engine/TracktionProjectRuntime.h"
#include "project/AudioClipEdit.h"
#include "project/MidiEdit.h"
#include "project/PunchEdit.h"
#include "project/RoutingEdit.h"
#include "project/PluginChainEdit.h"
#include "project/MissingPlugins.h"
#include "engine/AudioRecording.h"
#include "engine/MidiRecording.h"
#include "plugins/PluginCatalogue.h"
#include "engine/AutomationRuntime.h"
#include "storage/RecoveryStore.h"
#include "project/RenderPlan.h"
#include "version/GitRepository.h"
#include "version/RemoteSync.h"

#include <array>
#include <atomic>
#include <deque>

namespace ayotbi::desktop {

namespace testing { struct AutomationWorkflowAccess; struct ProductionAudioDriver; struct MixedRecordingWorkflowAccess; }

enum class KeyboardSource : unsigned { screen = 1, pad = 2, computer = 4 };
struct SampleMetadata;

struct AudioPreviewRange { project::Samples offset, length; };
struct AudioDeviceChoices { juce::String type; juce::StringArray inputs, outputs; };
struct MidiDeviceChoice { juce::String id, name; bool operator==(const MidiDeviceChoice&) const = default; };
struct RecordingMidiInput { juce::String device; project::Id track; };
struct MixerValues { double gainDb = 0, pan = 0; bool muted = false, solo = false; };
struct PluginLatencyStatus {
    std::vector<engine::PluginLatency> plugins;
    project::LatencyPlan paths;
    double sampleRateHz = 0;
    std::optional<int> inputSamples, outputSamples;
};

enum class RemoteOperation { save, push, fetch, pull };

enum class AutomationRecordMode { read = 1, touch, latch, write };

enum class MetronomeMode { off = 1, playbackAndRecording, recordingOnly };

struct PlaybackLoop {
    project::Ticks begin, end;
    bool enabled = false;
    bool operator==(const PlaybackLoop&) const = default;
};

struct TransportSettings {
    project::GridDivision grid = project::GridDivision::sixteenth;
    MetronomeMode metronome = MetronomeMode::off;
    engine::RecordingCountIn countIn = engine::RecordingCountIn::off;
    std::optional<PlaybackLoop> loop;
    bool punch = false;
};

enum class UnusedMediaAction { list, quarantine, restore };

class DesktopController : private juce::Timer {
public:
    explicit DesktopController(juce::File workspaceFolder, juce::File pluginCatalogue = {});
    ~DesktopController() override;
    [[nodiscard]] project::ProjectSnapshot snapshot() const;
    [[nodiscard]] juce::File audioFile(const std::string& hash) const;
    [[nodiscard]] const juce::File& folder() const { return folder_; }
    [[nodiscard]] bool busy() const { return busy_ || preparingRuntime_ || rendering_ || versionWriting_ || checkpointPending_ || playbackRequest_.has_value() || automationRecording(); }
    [[nodiscard]] bool editingLocked() const { return rendering_ || renderListening_ || versionWriting_ || mediaMoving_; }
    [[nodiscard]] bool projectOpeningAvailable() const { return !busy() && !inputActive() && !mediaMoving_; }
    [[nodiscard]] const std::set<project::Id>& missingPluginInstances() const;
    [[nodiscard]] bool renderListening() const { return renderListening_; }
    [[nodiscard]] juce::File listeningMixFile() const;
    [[nodiscard]] bool rendering() const { return rendering_; }
    [[nodiscard]] float renderProgress() const { return renderProgress_->load(); }
    [[nodiscard]] const juce::String& renderStatus() const { return renderStatus_; }
    [[nodiscard]] const juce::File& lastRenderFolder() const { return lastRenderFolder_; }
    void exportAudio(const project::RenderSettings&, const juce::File& destinationParent);
    void cancelRender();
    void openRenderedProject(const juce::File& packageFolder);
    void loadRemoteConnection();
    void startRemoteTransfer(RemoteOperation, version::RemoteLink, juce::File destination = {});
    void cancelRemoteTransfer();
    void openPulledProject();
    [[nodiscard]] const juce::String& remoteStatus() const { return remoteStatus_; }
    [[nodiscard]] const std::optional<version::RemoteLink>& remoteLink() const { return remoteLink_; }
    [[nodiscard]] std::uint64_t remoteLinkRevision() const { return remoteLinkRevision_; }
    [[nodiscard]] bool remoteTransferring() const { return static_cast<bool>(remoteCancelled_); }
    [[nodiscard]] bool hasPulledProject() const { return pulledFolder_.isDirectory(); }
    [[nodiscard]] bool remoteLinkLoaded() const { return remoteLinkLoaded_; }
    // Incoming and outgoing commit counts against the last fetched remote branch, read locally.
    void refreshRemoteCounts();
    [[nodiscard]] const std::optional<std::pair<int, int>>& remoteCounts() const { return remoteCounts_; }
    // True when the stored remote link targets the current branch, so push and sync apply to it.
    [[nodiscard]] bool remoteTracksCurrentBranch() const;
    // VS Code “Pull”: fetches the remote branch with its media, then moves the current branch forward to it or records a
    // merge commit on it. Like `git pull` it refuses to run over changes that are not committed. Conflicts stop in the
    // merge review; commitPullMerge() finishes them and abortPullMerge() drops them.
    void pullCurrentBranch();
    // The second half of a pull without contacting the server, like VS Code “Merge Branch…” with the remote branch:
    // brings the last fetched remote branch into the current branch. Fetch downloads the media this needs.
    void mergeFetchedBranch();
    // VS Code “Sync Changes”: pull, then push the current branch.
    void syncRemote();
    // True while the merge review holds the fetched remote branch being merged into the current branch.
    [[nodiscard]] bool pullMergePending() const;
    void commitPullMerge(version::Author, std::string message);
    void abortPullMerge();
    void pushCurrentBranch();
    // VS Code “Publish Branch”: point the remote link at the current branch and push it.
    void publishCurrentBranch();
    [[nodiscard]] const std::deque<juce::String>& gitLog() const { return gitLog_; }
    [[nodiscard]] std::uint64_t gitLogRevision() const { return gitLogRevision_; }
    void refreshVersions();
    void initialiseVersions();
    // Commit author from Git settings. Loaded in the background; empty until loaded or when Git has none.
    void loadVersionAuthor();
    void setVersionAuthor(version::Author, std::function<void(bool)> completion = {});
    [[nodiscard]] const std::optional<version::Author>& versionAuthor() const { return versionAuthor_; }
    [[nodiscard]] bool versionAuthorLoaded() const { return versionAuthorLoaded_; }
    // Music changes between HEAD and the current editing state, computed off the message thread without
    // blocking other work. Call refreshWorkingChanges() whenever the project or HEAD may have changed.
    void refreshWorkingChanges();
    [[nodiscard]] const std::vector<project::MusicChange>& workingChanges() const { return workingChanges_; }
    [[nodiscard]] bool workingChangesCurrent() const;
    [[nodiscard]] std::uint64_t workingChangesRevision() const { return workingChangesRevision_; }
    // Returns one changed object, or every change when empty, to the state recorded at HEAD as one Undo step.
    void discardWorkingChange(std::optional<project::MusicObject>);
    void commitVersion(version::Author, std::string message);
    [[nodiscard]] const std::optional<version::RepositoryStatus>& versionRepository() const { return versionRepository_; }
    [[nodiscard]] const std::vector<version::HistoryEntry>& versionHistory() const { return versionHistory_; }
    [[nodiscard]] const version::GraphPage& versionGraph() const { return versionGraph_; }
    [[nodiscard]] const std::string& versionGraphReference() const { return versionGraphReference_; }
    void selectVersionGraphReference(std::string reference);
    void loadMoreVersions();
    [[nodiscard]] const std::optional<std::string>& storedDocumentHash() const { return documentHash_; }
    [[nodiscard]] const juce::String& versionStatus() const { return versionStatus_; }
    void refreshBranches();
    void createBranch(std::string name);
    void branchFromVersion(std::string name, std::string commit);
    void switchBranch(std::string name);
    // Creates a branch from HEAD (or the given commit) and opens it, like VS Code's “Create new branch”.
    void createAndSwitchBranch(std::string name, std::optional<std::string> startCommit = {});
    [[nodiscard]] const std::vector<version::BranchInfo>& branchList() const { return branches_; }
    [[nodiscard]] const juce::String& branchStatus() const { return branchStatus_; }
    void compareWorkingVersion();
    void saveAndCommitVersion(version::Author, std::string message);
    void compareVersions(std::string before, std::string after);
    void previewVersionMerge(std::string sourceBranch);
    void resolveVersionMerge(project::MergeResolution);
    void commitVersionMerge(std::string resultBranch, version::Author, std::string message);
    [[nodiscard]] const std::optional<version::VersionComparison>& versionComparison() const { return versionComparison_; }
    [[nodiscard]] const std::optional<version::MergePreview>& mergePreview() const { return mergePreview_; }
    [[nodiscard]] const std::optional<version::CommitResult>& mergeCommit() const { return mergeCommit_; }
    [[nodiscard]] const juce::String& versionReviewStatus() const { return versionReviewStatus_; }
    [[nodiscard]] std::uint64_t versionReviewRevision() const { return versionReviewRevision_; }
    [[nodiscard]] bool dirty() const;
    [[nodiscard]] bool canCloseWithoutSaving() const { return pluginParameterEdits_.empty() && (!dirty() || pristine_); }
    [[nodiscard]] bool playing() const;
    [[nodiscard]] bool audioDeviceOpen() const;
    [[nodiscard]] juce::String audioDeviceSummary() const;
    [[nodiscard]] double positionSeconds() const;
    [[nodiscard]] const juce::String& status() const { return status_; }
    [[nodiscard]] bool canUndo() const;
    [[nodiscard]] bool canRedo() const;
    struct ImportPlacement {
        project::Id track;
        project::Ticks position;
    };
    void importFile(const juce::File&, std::optional<ImportPlacement> = {});
    void assignPadSample(const juce::File&, const project::Id& track, int note, const project::ProjectSnapshot& source);
    void clearPadSample(const project::Id& track, int note);
    void recoverRecording(const juce::File&);
    void open(const juce::File& projectFolder);
    void packProject(const juce::File& destination);
    void saveProjectTemplate(const juce::File& destination, storage::ProjectIdentity identity, std::function<void()> onPacked = {});
    enum class TemplateOpen { savedProject, draft };
    void createProjectFromTemplate(const juce::File& source, const juce::File& destination,
        TemplateOpen = TemplateOpen::savedProject);
    void updateUnusedMedia(UnusedMediaAction action, std::string hash,
        std::function<void(storage::StoreResult<std::vector<storage::ArchivedAudio>>)> completion);
    void relinkMissingAudio(std::string hash, const juce::File& source);
    [[nodiscard]] const std::optional<storage::MissingAudioReport>& missingMedia() const { return missingMedia_; }
    using SaveCompletion = std::function<void(const storage::SavedProjectSnapshot&)>;
    [[nodiscard]] bool canSaveProject() const { return !busy() && !editingLocked() && !inputActive(); }
    void requestSave(SaveCompletion = {});
    void save(SaveCompletion = {});
    void saveAs(const juce::File& destination, SaveCompletion = {});
    void saveAndExportAudio(project::RenderSettings, juce::File destinationParent);
    void createProject();
    void createDemo();
    void previewAudio(const juce::File&, std::optional<std::string> expectedHash = {}, std::optional<AudioPreviewRange> range = {});
    void previewMatchedSample(const juce::File&, const SampleMetadata&);
    void stopPreview();
    [[nodiscard]] bool previewing() const { return previewRequest_.has_value() || previewTransport_.isPlaying(); }
    void previewRender(const juce::File&);
    void playPause();
    void stop();
    void seek(double seconds);
    [[nodiscard]] std::optional<PlaybackLoop> playbackLoop() const;
    bool setPlaybackLoop(project::Ticks begin, project::Ticks end, std::optional<bool> enabled = {});
    void togglePlaybackLoop();
    [[nodiscard]] std::optional<project::PunchRange> punchRange() const;
    void togglePunchRecording();
    void setMetronome(MetronomeMode);
    void setRecordingCountIn(engine::RecordingCountIn);
    [[nodiscard]] MetronomeMode metronome() const { return metronome_; }
    [[nodiscard]] engine::RecordingCountIn recordingCountIn() const { return countIn_; }
    [[nodiscard]] TransportSettings transportSettings() const;
    void restoreTransportSettings(const TransportSettings&);
    bool execute(project::EditAction, std::optional<project::Id> undoGroup = {});
    [[nodiscard]] project::EditPreviewResult previewEdit(const project::EditRequest&) const;
    [[nodiscard]] project::EditResult executeEdit(const project::EditRequest&);
    [[nodiscard]] std::optional<project::EditResult> editResult(const project::Id& generation, const project::Id& requestId) const;
    bool editMixer(const project::Id& track, MixerValues, const project::ProjectSnapshot& expected, std::optional<project::Id> undoGroup = {});
    bool editMasterGain(double gainDb, const project::ProjectSnapshot& expected, std::optional<project::Id> undoGroup = {});
    bool editRouting(const project::RoutingEdit&, const project::ProjectSnapshot& expected);
    bool editAutomation(const project::AutomationEdit&, const project::ProjectSnapshot& expected);
    bool startAutomationRecording(const project::AutomationAddress&, double initialValue);
    bool armAutomationRecording(const project::AutomationAddress&, AutomationRecordMode, double initialValue);
    bool recordAutomationControl(const project::AutomationAddress&, double value, const project::Id& gesture);
    void endAutomationGesture(const project::AutomationAddress&, const project::Id& gesture);
    bool recordAutomationValue(double);
    bool finishAutomationRecording(bool continuePlaying = false);
    void cancelAutomationRecording();
    [[nodiscard]] bool automationArmed() const { return automationArm_.has_value(); }
    [[nodiscard]] bool automationRecording() const { return automationTake_ != nullptr; }
    [[nodiscard]] bool automationWriting() const { return automationTake_ && automationTake_->write != nullptr; }
    [[nodiscard]] engine::MeterLevel readLevels(const project::Id& track);
    [[nodiscard]] bool hasTrackInstrument(const project::Id& track, const project::ProjectSnapshot&) const;
    [[nodiscard]] bool canMovePlugin(const project::Id& track, const project::Id& plugin, project::PluginChainDirection,
        const project::ProjectSnapshot&) const;
    [[nodiscard]] std::vector<juce::PluginDescription> pluginReplacements(const project::Id& plugin,
        const project::ProjectSnapshot&) const;
    bool movePlugin(const project::Id& track, const project::Id& plugin, project::PluginChainDirection, const project::ProjectSnapshot&);
    bool removePlugin(const project::Id& track, const project::Id& plugin, const project::ProjectSnapshot&);
    bool replacePlugin(const project::Id& track, const project::Id& plugin, const std::string& identity, const project::ProjectSnapshot&);
    bool openPluginEditor(const project::Id&, const project::ProjectSnapshot& expected);
    void exportPluginPreset(const project::Id&, const juce::File&, const project::ProjectSnapshot& expected);
    void applyPluginPreset(const project::Id&, const juce::File&, const project::ProjectSnapshot& expected);
    [[nodiscard]] std::vector<engine::InstrumentOutputBus> instrumentOutputs(const project::Id&) const;
    bool setInstrumentOutput(const project::Id&, int busIndex, std::optional<project::Id> destination,
        const project::ProjectSnapshot& expected);
    [[nodiscard]] bool hasPluginSidechainInput(const project::Id&) const;
    bool setPluginSidechain(const project::Id&, std::optional<project::Id> source, const project::ProjectSnapshot& expected);
    [[nodiscard]] std::vector<std::pair<std::string, juce::String>> pluginParameters(const project::Id&) const;
    void setPluginParameter(const project::Id&, const std::string&, float, const project::ProjectSnapshot& expected);
    [[nodiscard]] std::optional<float> pluginParameterValue(const project::Id&, const std::string&) const;
    void queuePluginParameter(const tracktion::engine::Edit&, const project::Id&, std::string parameterId, float value,
        std::optional<project::Id> undoGroup);
    bool setPluginBypassed(const project::Id&, bool, const project::ProjectSnapshot& expected);
    [[nodiscard]] storage::StoreResult<PluginLatencyStatus> pluginLatencyStatus() const;
    bool editTempo(double bpm, const project::ProjectSnapshot& expected, project::Ticks position = {});
    bool editMeter(int numerator, int denominator, const project::ProjectSnapshot& expected, project::Ticks position = {});
    bool removeTimePoint(project::TimeMapKind, project::Ticks position, const project::ProjectSnapshot& expected);
    [[nodiscard]] project::GridDivision gridDivision() const;
    void setGridDivision(project::GridDivision);
    [[nodiscard]] double timelineZoom() const { return timelineZoom_; }
    void setTimelineZoom(double pixelsPerSecond);
    [[nodiscard]] project::Ticks snapArrangementPosition(const project::Project&, project::Ticks) const;
    bool applyClipCommands(project::ClipEditPlan, const project::ProjectSnapshot& expected);
    void setTrackFrozen(const project::Id&, bool frozen);
    void bounceTracks(std::vector<project::Id> tracks, bool group, std::function<void(project::Id)> onComplete = {});
    void consolidateClips(const std::set<project::Id>&, std::function<void(project::Id)> onComplete = {});
    bool editClip(const project::AudioClipEdit&, const project::ProjectSnapshot& expected);
    void normalizeAudioClipPeak(const project::Id&, double targetDbfs);
    [[nodiscard]] std::vector<AudioDeviceChoices> audioDeviceChoices() const;
    [[nodiscard]] bool inputActive() const;
    [[nodiscard]] const std::set<project::Id>& monitoringTracks() const { return monitoringTracks_; }
    [[nodiscard]] bool recording() const;
    void addAudioTrack();
    bool renameTrack(const project::Id&, juce::String name, const project::ProjectSnapshot& expected);
    bool moveTrack(const project::Id&, std::size_t destination, const project::ProjectSnapshot& expected);
    void startInput(engine::AudioDeviceConfiguration, std::vector<project::Id> targets, bool record, bool monitor,
        std::optional<RecordingMidiInput> midi = {});
    void stopInput();
    void addMidiTrack();
    bool editMidi(const project::MidiEdit&, const project::ProjectSnapshot& expected);
    [[nodiscard]] std::vector<juce::PluginDescription> instruments() const;
    void scanInstrument(const juce::File&, const project::Id& autoConnect = {});
    void connectInstrument(const project::Id& track, const std::string& identity);
    [[nodiscard]] std::vector<juce::PluginDescription> effects() const;
    void scanEffect(const juce::File&, const project::Id& autoConnect = {});
    void connectEffect(const project::Id& track, const std::string& identity);
    [[nodiscard]] std::vector<MidiDeviceChoice> midiDeviceChoices() const;
    void prepareKeyboard();
    [[nodiscard]] bool midiInputActive() const { return midiRecorder_->active(); }
    [[nodiscard]] bool performanceKeyboardAvailable() const;
    void sendKeyboardNote(int pitch, float velocity, bool on, KeyboardSource);
    void releaseKeyboardNotes(KeyboardSource);
    void startMidiInput(const juce::String& input, const project::Id& target, bool record, project::MidiCaptureOptions = {});
    void importMidiFile(const juce::File&);
    void exportMidiFile(const juce::File&, int format);
    void exportMidiBackups(const juce::File& folder);
    [[nodiscard]] bool canRecoverMidiPerformance() const;
    void recoverMidiPerformance();
    [[nodiscard]] bool hasPendingMidiBackup() const { return !midiBackups_.empty(); }
    void saveRecovery();
    void refreshRecoveries();
    void restoreRecovery(std::int64_t sequence);
    void exportRecoveryMidi(std::int64_t sequence, const juce::File& destination);
    void collectLocalCache();
    [[nodiscard]] bool recoveryWriting() const { return recoveryWriting_; }
    [[nodiscard]] bool canRestoreRecovery() const;
    [[nodiscard]] const storage::RecoveryListing& recoveries() const { return recoveries_; }
    [[nodiscard]] const juce::String& recoveryStatus() const { return recoveryStatus_; }
    [[nodiscard]] const std::optional<std::string>& savedDocumentHash() const { return documentHash_; }
    std::function<void()> onChange;
    std::function<void(SaveCompletion)> onChooseSaveLocation;
    std::function<void()> onProjectSavedAs;
    std::function<void()> onMissingMedia;
    std::function<void(const std::vector<RecordedTakeSelection>&)> onTakesCommitted;
    std::function<void(const project::Project&, const project::MissingPluginImpact&)> onMissingPlugins;

private:
    juce::File missingMediaFolder_;
    std::optional<storage::MissingAudioReport> missingMedia_;

    enum class TrackRenderAction { bounce, folderBounce, freeze };
    void renderTrackAudio(std::vector<project::Id>, TrackRenderAction, std::function<void(project::Id)> onComplete = {});

    [[nodiscard]] std::optional<project::ValidationIssue> editBlocker() const;
    project::EditResult commitEdit(const project::EditRequest&);
    bool applyTimeMapEdit(std::variant<project::Apply, project::ValidationIssues>, const project::ProjectSnapshot& expected);
    struct PluginParameterEdit {
        project::Id generation, pluginId;
        std::string parameterId;
        float value;
        std::optional<project::Id> undoGroup;
    };
    struct OpenPluginEditor {
        project::Id pluginId;
        juce::Rectangle<int> bounds;
    };
    [[nodiscard]] std::vector<OpenPluginEditor> openPluginEditors() const;
    void restorePluginEditors(const std::vector<OpenPluginEditor>&);
    void refreshPluginEditorAvailability();
    [[nodiscard]] bool canEditAutomationPlugin(const project::Id&) const;
    storage::StoreResult<std::optional<project::Put<project::Plugin>>> automationRegistration(
        const project::AutomationAddress&, const project::Project&);
    void schedulePluginParameterEdits();
    bool applyPluginParameterEdits();
    storage::StoreResult<storage::CapturedPluginState> capturePresetState(const project::Id&, const project::ProjectSnapshot& expected);
    std::deque<PluginParameterEdit> pluginParameterEdits_;
    bool flushingPluginParameters_ = false;
    bool pluginParameterUpdateScheduled_ = false;

    [[nodiscard]] bool isInstrumentPlugin(const project::Plugin&) const;
    bool applyPluginChainEdit(const project::Id& track, const project::Id& plugin, const project::PluginChainEdit&,
        const project::ProjectSnapshot&);
    void applyPlaybackLoop();
    void applyMetronome();
    MetronomeMode metronome_ = MetronomeMode::off;
    engine::RecordingCountIn countIn_ = engine::RecordingCountIn::off;
    struct WorkspaceLoop {
        project::Id projectId;
        juce::File folder;
        PlaybackLoop range;
    };
    std::optional<WorkspaceLoop> playbackLoop_;
    bool punchEnabled_ = false;
    std::optional<project::PunchRange> recordingPunch_;
    std::optional<CycleCapture> recordingCycle_;

    friend struct testing::AutomationWorkflowAccess;
    friend struct testing::ProductionAudioDriver;
    friend struct testing::MixedRecordingWorkflowAccess;

    struct AutomationArm {
        project::Id generation;
        project::AutomationAddress address;
        AutomationRecordMode mode;
    };
    struct AutomationRecordingState {
        project::ProjectSnapshot source;
        project::AutomationTake take;
        std::unique_ptr<engine::AutomationWrite> write;
        double lastValue = 0;
        project::Id gesture;
    };
    struct Completion { DesktopController* owner; };
    static void post(std::weak_ptr<Completion>, std::function<void(DesktopController&)>);
    void changed(juce::String status);
    void activateProject(std::unique_ptr<session::ProjectSession>, std::shared_ptr<storage::ProjectStore>,
        juce::File, std::optional<std::string> hash);
    void openProjectFolder(const juce::File&, TemplateOpen);
    void addImported(const std::vector<ImportedAudio>&, std::optional<ImportPlacement> = {});
    using AudioImportCompletion = std::function<void(DesktopController&, const ImportedAudio&)>;
    void startAudioImport(const juce::File&, bool recover, AudioImportCompletion);
    void startPermittedInput(const engine::AudioDeviceConfiguration&, const std::vector<project::Id>&, bool record, bool monitor,
        const std::optional<RecordingMidiInput>&);
    void finishInput(engine::AudioRecordingResult);
    void finishMixedInput();
    void finalizeAudioInput(engine::AudioRecordingResult, std::optional<engine::MidiRecordingResult>);
    [[nodiscard]] static storage::StoreResult<ImportedRecording> planRecordedMidi(
        const project::ProjectSnapshot&, project::Apply, const project::MidiCaptureOptions&,
        std::optional<project::PunchRange>, std::optional<project::TakeRange>);
    juce::String closeInputDevice();
    bool ensureAudioOutput();
    void startPreview(std::unique_ptr<juce::AudioFormatReader>, juce::String status, std::shared_ptr<juce::TemporaryFile> = {});
    void registerPlugins(const std::vector<juce::PluginDescription>&);
    void scanPluginForRole(const juce::File&, const project::Id&, bool instrument);
    void finishMidiInput(engine::MidiRecordingResult);
    [[nodiscard]] engine::TracktionProjectRuntime& runtime() const;
    [[nodiscard]] storage::StoreResult<std::unique_ptr<session::ProjectRuntime>> prepareRuntime(const project::ProjectSnapshot&);
    [[nodiscard]] storage::StoreResult<std::unique_ptr<session::ProjectRuntime>> prepareRuntime(const project::ProjectSnapshot&,
        const storage::ProjectStore&, const std::optional<project::Project>& playback = {});
    void timerCallback() override;
    void startRecoverySave(bool checkpoint, bool manual);
    void failRecovery(const storage::StoreError&);
    void startVersionJob(bool initialise, std::optional<version::CommitRequest> commit = {});
    void readVersionGraph(std::string reference, bool append);
    void startBranchListing(std::optional<std::string> create = {}, std::optional<std::string> startCommit = {});
    void startMergePreview(version::MergeRequest);
    void clearVersionReview();
    void changedVersionReview(juce::String);
    struct BranchTransition {
        version::WorkspaceCandidate candidate;
        std::shared_ptr<storage::ProjectStore> store;
        std::unique_ptr<session::ProjectSession> session;
        project::ProjectSnapshot source;
    };

    juce::File folder_;
    std::shared_ptr<storage::ProjectStore> store_;
    engine::RecordingDiagnostics diagnostics_;
    std::unique_ptr<tracktion::engine::Engine> engine_;
    juce::TimeSliceThread previewThread_ { "Audio preview" };
    juce::AudioTransportSource previewTransport_;
    juce::AudioSourcePlayer previewPlayer_;
    std::shared_ptr<juce::TemporaryFile> previewFile_;
    std::unique_ptr<juce::AudioFormatReaderSource> previewReader_;
    std::optional<project::Id> previewRequest_;
    std::shared_ptr<std::atomic_bool> previewCancel_;
    std::unique_ptr<engine::AudioRecording> recorder_;
    std::unique_ptr<engine::MidiRecording> midiRecorder_;
    engine::PluginRegistry plugins_;
    std::unique_ptr<session::ProjectSession> session_;
    std::optional<storage::SavedProjectSnapshot> saved_;
    std::optional<std::string> documentHash_;
    std::optional<project::ProjectSnapshot> recordingSource_;
    struct MixedInputCapture {
        std::optional<engine::AudioRecordingResult> audio;
        std::optional<engine::MidiRecordingResult> midi;
    };
    std::optional<MixedInputCapture> mixedInput_;
    std::set<project::Id> monitoringTracks_;
    std::vector<project::Id> recordingTargets_;
    juce::File recordingFolder_;
    juce::File catalogueFile_;
    juce::String keyboardId_;
    std::array<unsigned, 128> keyboardNotes_ {};
    std::vector<engine::MidiBackup> midiBackups_;
    project::MidiCaptureOptions midiCaptureOptions_;
    std::optional<project::TakeRange> midiCycle_;
    bool busy_ = false;
    bool mediaMoving_ = false;
    bool pristine_ = true;
    project::GridDivision gridDivision_ = project::GridDivision::sixteenth;
    double timelineZoom_ = 90.0;
    bool devicesReady_ = false;
    std::optional<project::Id> playbackRequest_;
    storage::RecoveryListing recoveries_;
    juce::String recoveryStatus_ = juce::String::fromUTF8("10초마다 자동 저장 · 프로젝트 파일과 Undo 유지");
    bool recoveryWriting_ = false, checkpointPending_ = false, recoveryFailed_ = false, preparingRuntime_ = false;
    std::optional<storage::SnapshotIdentity> recoveryIdentity_;
    storage::RecoveryKind recoveryKind_ = storage::RecoveryKind::modelDraft;
    std::optional<AutomationArm> automationArm_;
    std::unique_ptr<AutomationRecordingState> automationTake_;
    juce::String status_ = juce::String::fromUTF8("준비됨 · 오디오 파일을 가져오세요");
    std::shared_ptr<Completion> completion_;
    std::shared_ptr<std::atomic_bool> cancelled_ = std::make_shared<std::atomic_bool>(false);
    juce::ThreadPool io_ { 1 };
    // Read-only source control queries run here so they never wait behind saves, renders or transfers.
    juce::ThreadPool scm_ { 1 };
    bool rendering_ = false, renderListening_ = false;
    std::optional<project::Project> renderedPlayback_;
    std::shared_ptr<std::atomic_bool> renderCancelled_ = std::make_shared<std::atomic_bool>(false);
    std::shared_ptr<std::atomic<float>> renderProgress_ = std::make_shared<std::atomic<float>>(0);
    juce::String renderStatus_ = juce::String::fromUTF8("프로젝트를 저장한 뒤 WAV로 내보내세요.");
    juce::File lastRenderFolder_;
    std::shared_ptr<std::atomic_bool> remoteCancelled_;
    std::optional<version::RemoteLink> remoteLink_;
    std::uint64_t remoteLinkRevision_ = 0;
    juce::File pulledFolder_;
    juce::String remoteStatus_ = juce::String::fromUTF8("원격 브랜치를 선택하세요.");
    bool versionWriting_ = false;
    std::optional<version::RepositoryStatus> versionRepository_;
    std::vector<version::HistoryEntry> versionHistory_;
    version::GraphPage versionGraph_;
    std::string versionGraphReference_;
    juce::String versionStatus_ = juce::String::fromUTF8("저장한 프로젝트를 버전으로 기록합니다.");
    std::vector<version::BranchInfo> branches_;
    juce::String branchStatus_ = juce::String::fromUTF8("브랜치를 열기 전에 재생·입력을 정지해주세요.");
    std::optional<version::VersionComparison> versionComparison_;
    std::optional<version::MergePreview> mergePreview_;
    std::optional<version::CommitResult> mergeCommit_;
    juce::String versionReviewStatus_;
    std::uint64_t versionReviewRevision_ = 0;
    std::unique_ptr<BranchTransition> branchTransition_;
    std::optional<version::Author> versionAuthor_;
    std::optional<std::string> switchAfterCreate_;
    enum class RemoteFollowUp { none, pushAfterSave };
    // A received version opened as a session, waiting for the branch to move before it replaces the current one.
    struct PullTransition {
        std::unique_ptr<session::ProjectSession> session;
        std::shared_ptr<const version::MergeCandidate> candidate;
        version::BranchAdvance advance;
        std::string commit;
        version::RemoteLink link;
        bool push = false;
    };
    std::unique_ptr<PullTransition> pullTransition_;
    void startPull(bool push, bool fetch);
    [[nodiscard]] bool editorMatchesSaved() const;
    void applyPull(std::unique_ptr<PullTransition>, version::Author, std::string message);
    RemoteFollowUp remoteFollowUp_ = RemoteFollowUp::none;
    bool remoteLinkLoaded_ = false, remoteCountsLoading_ = false;
    std::optional<std::pair<int, int>> remoteCounts_;
    std::deque<juce::String> gitLog_;
    std::uint64_t gitLogRevision_ = 0;
    void logGit(const juce::String&);
    bool versionAuthorLoaded_ = false, versionAuthorLoading_ = false;
    struct WorkingKey {
        project::Id generation;
        project::Revision revision = 0;
        std::string head;
        bool operator==(const WorkingKey&) const = default;
    };
    [[nodiscard]] std::optional<WorkingKey> workingKey() const;
    std::vector<project::MusicChange> workingChanges_;
    std::optional<WorkingKey> workingKey_, workingPending_;
    std::uint64_t workingChangesRevision_ = 0;
};

}
