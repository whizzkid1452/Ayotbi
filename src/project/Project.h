#pragma once

#include <compare>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace ayotbi::project {

using Id = std::string;

struct Ticks {
    std::int64_t value = 0;
    auto operator<=>(const Ticks&) const = default;
};

struct Samples {
    std::int64_t value = 0;
    auto operator<=>(const Samples&) const = default;
};

enum class TrackKind { audio, midi, bus };
enum class PluginFormat { vst3, audioUnit };
enum class RouteKind { output, send, instrumentOutput };
enum class AutomationTarget { trackGain, trackPan, pluginParameter };

inline constexpr int trackColourCount = 16;

struct FrozenTrackAudio {
    std::string assetHash;
    Ticks position;
    bool operator==(const FrozenTrackAudio&) const = default;
};

inline constexpr int firstDrumPadNote = 36;
inline constexpr int drumPadCount = 16;
// Tracktion loads every assigned sound as a full float buffer while preparing an edit.
inline constexpr std::int64_t drumSampleBufferBytes = 256LL * 1024 * 1024;

struct PadSample {
    std::string assetHash;
    std::string name;
    bool operator==(const PadSample&) const = default;
};

struct Track {
    std::string name;
    TrackKind kind = TrackKind::audio;
    double gainDb = 0.0;
    double pan = 0.0;
    bool muted = false;
    bool solo = false;
    std::vector<Id> pluginChain;
    bool enabled = true;
    // Index into the desktop track palette. Empty means the colour follows the track position.
    std::optional<int> colour;
    std::optional<Id> folderId;
    std::optional<FrozenTrackAudio> frozen {};
    std::map<int, PadSample> drumPads {};
    bool operator==(const Track&) const = default;
};

struct TrackFolder {
    std::string name;
    std::optional<Id> parentId;
    bool collapsed = false;
    bool linkedEditing = false;
    bool operator==(const TrackFolder&) const = default;
};

inline constexpr int maxTrackFolderDepth = 6;

struct AudioAsset {
    int sampleRateHz = 48000;
    int channels = 2;
    Samples length;
    bool operator==(const AudioAsset&) const = default;
};

template <typename Unit>
struct ClipLoop {
    Unit phase;
    Unit length;
    bool operator==(const ClipLoop&) const = default;
};

inline constexpr int maxClipRepetitions = 128;

struct WarpAnchor {
    Samples source;
    Ticks beat;
    auto operator<=>(const WarpAnchor&) const = default;
};

struct AudioClip {
    Id trackId;
    std::string assetHash;
    Ticks position;
    Samples sourceOffset;
    Samples sourceLength;
    Samples fadeIn;
    Samples fadeOut;
    double gainDb = 0.0;
    std::optional<double> sourceBpm;
    int transposeSemitones = 0;
    std::optional<ClipLoop<Samples>> loop {};
    // Full-source coordinates allow trimmed and split clips to share the same timing map.
    std::vector<WarpAnchor> warp {};
    [[nodiscard]] Samples playbackLength() const { return loop ? loop->length : sourceLength; }
    [[nodiscard]] bool hasSampleAdjustment() const { return sourceBpm || transposeSemitones != 0; }
    bool operator==(const AudioClip&) const = default;
};

struct Note {
    Ticks position;
    Ticks length;
    int pitch = 60;
    int velocity = 100;
    bool operator==(const Note&) const = default;
};

struct MidiControl {
    Ticks position;
    int controller = -1; // -1 is pitch bend. CC uses a controller number from 0 to 127.
    int value = 8192;
    int order = 0;
    bool operator==(const MidiControl&) const = default;
};

struct Pattern {
    Ticks length;
    std::map<Id, Note> notes;
    std::map<Id, MidiControl> controls {};
    bool operator==(const Pattern&) const = default;
};

struct MidiClip {
    Id trackId;
    Id patternId;
    Ticks position;
    Ticks sourceOffset;
    Ticks length;
    std::optional<ClipLoop<Ticks>> loop {};
    [[nodiscard]] Ticks playbackLength() const { return loop ? loop->length : length; }
    bool operator==(const MidiClip&) const = default;
};

struct Plugin {
    PluginFormat format = PluginFormat::vst3;
    std::string identifier;
    std::optional<std::string> stateHash;
    std::map<std::string, double> parameters;
    bool bypassed = false;
    std::map<std::string, double> parameterOverrides {};
    std::optional<Id> sidechainSource {};

    [[nodiscard]] const std::map<std::string, double>& parameterSettings() const
    {
        return stateHash ? parameterOverrides : parameters;
    }

    bool operator==(const Plugin&) const = default;
};

inline constexpr int maxInstrumentOutputBus = 128;

struct InstrumentOutput {
    Id pluginId;
    int busIndex = 0;
    bool operator==(const InstrumentOutput&) const = default;
};

struct Route {
    Id sourceTrackId;
    std::optional<Id> destinationTrackId; // No track means the master output.
    RouteKind kind = RouteKind::output;
    double gainDb = 0.0;
    bool preFader = false;
    std::optional<InstrumentOutput> instrumentOutput {};
    bool operator==(const Route&) const = default;
};

struct AutomationPoint {
    Ticks position;
    double value = 0.0;
    bool operator==(const AutomationPoint&) const = default;
};

struct AutomationLane {
    AutomationTarget target = AutomationTarget::trackGain;
    Id targetId;
    std::string parameterId;
    std::map<Id, AutomationPoint> points;
    bool operator==(const AutomationLane&) const = default;
};

struct TempoPoint {
    Id id;
    Ticks position;
    double bpm = 120.0;
    bool operator==(const TempoPoint&) const = default;
};

struct TimeSignature {
    Id id;
    Ticks position;
    int numerator = 4;
    int denominator = 4;
    bool operator==(const TimeSignature&) const = default;
};

struct TimelineMarker {
    std::string name;
    Ticks position;
    bool operator==(const TimelineMarker&) const = default;
};

struct TakeSection {
    Id takeId;
    Ticks begin, end;
    bool wholeTake = false;
    bool operator==(const TakeSection&) const = default;
};

struct TakeGroup {
    Id trackId;
    std::map<Id, AudioClip> audioTakes;
    std::map<Id, MidiClip> midiTakes;
    std::vector<TakeSection> sections;
    std::optional<Id> captureGroup {};
    std::vector<Id> takeOrder {};
    bool operator==(const TakeGroup&) const = default;
};

enum class Scale { major, naturalMinor, harmonicMinor, dorian, mixolydian, majorPentatonic, minorPentatonic };

struct MusicalKey {
    int root = 0;
    Scale scale = Scale::major;
    bool operator==(const MusicalKey&) const = default;
};

[[nodiscard]] bool scaleContains(const MusicalKey&, int pitch) noexcept;

inline constexpr int musicalKeyProjectSchema = 5;
inline constexpr int audioSampleProjectSchema = 6;
inline constexpr int clipLoopProjectSchema = 7;
inline constexpr int trackFolderProjectSchema = 8;
inline constexpr int cycleTakeProjectSchema = 9;
inline constexpr int sidechainProjectSchema = 10;
inline constexpr int instrumentOutputProjectSchema = 11;
inline constexpr int frozenTrackProjectSchema = 12;
inline constexpr int drumPadProjectSchema = 13;
inline constexpr int manualWarpProjectSchema = 14;
inline constexpr int barOriginProjectSchema = 15;
inline constexpr int latestProjectSchema = barOriginProjectSchema;
inline constexpr double minSampleBpm = 20.0, maxSampleBpm = 300.0;
inline constexpr int maxSampleTranspose = 48;

struct Project {
    int schemaVersion = 1;
    Id id;
    std::string name;
    int ticksPerQuarter = 960;
    int sampleRateHz = 48000;
    double masterGainDb = 0.0;
    std::vector<TempoPoint> tempoMap { { "tempo-initial", { 0 }, 120.0 } };
    std::vector<TimeSignature> timeSignatures { { "meter-initial", { 0 }, 4, 4 } };
    std::vector<Id> trackOrder;
    std::map<Id, Track> tracks;
    std::map<std::string, AudioAsset> assets;
    std::map<Id, AudioClip> audioClips;
    std::map<Id, Pattern> patterns;
    std::map<Id, MidiClip> midiClips;
    std::map<Id, Plugin> plugins;
    std::map<Id, Route> routes;
    std::map<Id, AutomationLane> automation;
    std::map<Id, TimelineMarker> markers;
    std::map<Id, TakeGroup> takeGroups;
    std::optional<MusicalKey> musicalKey;
    std::map<Id, TrackFolder> trackFolders;
    Ticks barOne {};
    bool operator==(const Project&) const = default;
};

struct ValidationIssue {
    std::string path;
    std::string code;
    std::string message;
    bool operator==(const ValidationIssue&) const = default;
};

using ValidationIssues = std::vector<ValidationIssue>;
using ProjectReadResult = std::variant<Project, ValidationIssues>;
using ProjectWriteResult = std::variant<std::string, ValidationIssues>;

[[nodiscard]] bool validMidiControl(const MidiControl&, Ticks patternLength);
[[nodiscard]] ValidationIssues validateProject(const Project&);
[[nodiscard]] bool isObjectId(std::string_view);
[[nodiscard]] ProjectReadResult readProjectJson(std::string_view);
[[nodiscard]] ProjectWriteResult writeProjectJson(const Project&);

}
