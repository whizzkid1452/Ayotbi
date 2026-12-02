#pragma once

#include "Project.h"

#include <memory>
#include <set>
#include <functional>

namespace ayotbi::project {

enum class PutMode { create, replace };

template <typename T>
struct Put {
    Id id;
    T value;
    PutMode mode = PutMode::create;
};

template <typename T>
struct Erase { Id id; };

struct SetSettings {
    std::string name;
    int ticksPerQuarter = 960;
    int sampleRateHz = 48000;
    double masterGainDb = 0.0;
};
struct SetTrackOrder { std::vector<Id> ids; };
struct SetTimeMap {
    std::vector<TempoPoint> tempo;
    std::vector<TimeSignature> meters;
    std::optional<Ticks> barOne {};
};
struct SetMusicalKey { std::optional<MusicalKey> value; };
using Command = std::variant<SetSettings, SetTrackOrder, SetTimeMap,
    Put<Track>, Erase<Track>, Put<AudioAsset>, Erase<AudioAsset>,
    Put<AudioClip>, Erase<AudioClip>, Put<Pattern>, Erase<Pattern>,
    Put<MidiClip>, Erase<MidiClip>, Put<Plugin>, Erase<Plugin>,
    Put<Route>, Erase<Route>, Put<AutomationLane>, Erase<AutomationLane>,
    Put<TimelineMarker>, Erase<TimelineMarker>, Put<TakeGroup>, Erase<TakeGroup>, SetMusicalKey,
    Put<TrackFolder>, Erase<TrackFolder>>;
struct Apply {
    std::vector<Command> commands;
    // Preserve the captured live state of plugins changed by this edit in the
    // previous Undo snapshot.
    std::vector<Put<Plugin>> pluginUndoStates {};
};
struct Undo {};
struct Redo {};
using EditAction = std::variant<Apply, Undo, Redo>;
using Revision = std::uint64_t;

struct EditRequest {
    Id requestId;
    Id generation;
    Revision baseRevision = 0;
    EditAction action;
    int commandVersion = 1;
    std::optional<Id> undoGroup = {};
};

struct EditResult {
    bool accepted = false;
    Revision revision = 0;
    std::vector<std::string> changedPaths;
    ValidationIssues errors;
    bool operator==(const EditResult&) const = default;
};

struct ProjectSnapshot {
    std::shared_ptr<const Project> project;
    Id generation;
    Revision revision = 0;
};

struct EditPreview {
    ProjectSnapshot source;
    std::shared_ptr<const Project> candidate;
    std::vector<std::string> changedPaths;
    std::shared_ptr<const Project> undoProject;
};

using EditPreviewResult = std::variant<EditPreview, ValidationIssues>;
using SnapshotValidator = std::function<ValidationIssues(const ProjectSnapshot&)>;

// Single control-thread owner. Never call from an audio callback.
// A new editor after load/switch requires a new generation supplied by the caller.
class Editor {
public:
    explicit Editor(Project, Id generation, std::size_t undoLimit = 128, std::size_t requestLimit = 4096);
    [[nodiscard]] ProjectSnapshot snapshot() const;
    // Checks a candidate against the current model without preparing a runtime or recording the request.
    [[nodiscard]] EditPreviewResult preview(const EditRequest&) const;
    [[nodiscard]] EditResult execute(const EditRequest&, const SnapshotValidator& prepare = {});
    [[nodiscard]] std::optional<EditResult> resultFor(const Id& requestId) const;
    [[nodiscard]] bool canUndo() const;
    [[nodiscard]] bool canRedo() const;
    [[nodiscard]] std::set<std::string> referencedContent() const;
    [[nodiscard]] std::vector<std::shared_ptr<const Project>> retainedProjects() const { return history_; }
    [[nodiscard]] std::size_t requestCount() const { return requests_.size(); }
    [[nodiscard]] bool requestCapacityReached() const { return requests_.size() >= requestLimit_; }
    // Caller first persists the exact current snapshot. A fresh activation
    // invalidates old-generation requests while preserving all Undo/Redo states.
    [[nodiscard]] Editor checkpointed(Id newGeneration) const;
    [[nodiscard]] Editor copiedForSaveAs(Project persisted, Id newGeneration) const;

private:
    [[nodiscard]] EditPreviewResult evaluate(const EditRequest&) const;

    struct CachedRequest { std::string fingerprint; EditResult result; };
    Id generation_;
    Revision revision_ = 0;
    std::vector<std::shared_ptr<const Project>> history_;
    std::size_t cursor_ = 0;
    std::size_t undoLimit_;
    std::size_t requestLimit_;
    std::map<Id, CachedRequest> requests_;
    std::optional<Id> undoGroup_;
};

}
