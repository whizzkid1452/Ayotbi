#include "Project.h"
#include "ClipLoop.h"
#include "RenderPlan.h"
#include "TakeEdit.h"
#include "TimeGrid.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <initializer_list>
#include <set>

namespace ayotbi::project {
bool isObjectId(std::string_view text)
{
    return !text.empty() && text.size() <= 128
        && std::all_of(text.begin(), text.end(), [](unsigned char ch) {
            return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')
                || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_';
        });
}

namespace {

bool validScale(Scale scale)
{
    return scale >= Scale::major && scale <= Scale::minorPentatonic;
}

consteval int intervalMask(std::initializer_list<int> intervals)
{
    int mask = 0;
    for (const int interval : intervals) mask |= 1 << interval;

    return mask;
}

int scaleIntervals(Scale scale)
{
    switch (scale) {
        case Scale::major: return intervalMask({ 0, 2, 4, 5, 7, 9, 11 });
        case Scale::naturalMinor: return intervalMask({ 0, 2, 3, 5, 7, 8, 10 });
        case Scale::harmonicMinor: return intervalMask({ 0, 2, 3, 5, 7, 8, 11 });
        case Scale::dorian: return intervalMask({ 0, 2, 3, 5, 7, 9, 10 });
        case Scale::mixolydian: return intervalMask({ 0, 2, 4, 5, 7, 9, 10 });
        case Scale::majorPentatonic: return intervalMask({ 0, 2, 4, 7, 9 });
        case Scale::minorPentatonic: return intervalMask({ 0, 3, 5, 7, 10 });
    }

    return 0;
}

bool isHash(std::string_view text)
{
    return text.size() == 64 && std::all_of(text.begin(), text.end(), [](char ch) {
        return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
    });
}

bool rangeFits(std::int64_t start, std::int64_t length, std::int64_t limit)
{
    return start >= 0 && length > 0 && start <= limit && length <= limit - start;
}

}

bool validMidiControl(const MidiControl& control, Ticks patternLength)
{
    return control.position.value >= 0 && control.position < patternLength
        && control.controller >= -1 && control.controller <= 127 && control.order >= 0
        && control.value >= 0 && control.value <= (control.controller == -1 ? 16383 : 127);
}

bool scaleContains(const MusicalKey& key, int pitch) noexcept
{
    if (key.root < 0 || key.root > 11 || pitch < 0 || pitch > 127) return false;

    const auto interval = (pitch + 12 - key.root) % 12;
    return (scaleIntervals(key.scale) & (1 << interval)) != 0;
}

ValidationIssues validateProject(const Project& project)
{
    ValidationIssues issues;
    auto check = [&](bool valid, std::string path, std::string code, std::string message) {
        if (!valid) issues.push_back({ std::move(path), std::move(code), std::move(message) });
    };
    std::set<Id> ids;
    auto registerId = [&](const Id& id, const std::string& path) {
        check(isObjectId(id), path, "invalid_id", "IDs must contain 1-128 ASCII letters, digits, underscores or hyphens");
        check(ids.insert(id).second, path, "duplicate_id", "Object IDs must be unique within a project");
    };
    auto finite = [&](double value, const std::string& path) {
        check(std::isfinite(value), path, "invalid_number", "Value must be finite");
    };
    auto trackExists = [&](const Id& id, const std::string& path) {
        check(project.tracks.contains(id), path, "missing_track", "Referenced track does not exist");
    };

    registerId(project.id, "id");
    check(project.schemaVersion >= 1 && project.schemaVersion <= latestProjectSchema,
          "schemaVersion", "unsupported_schema", "Project schema version is unsupported");
    check(project.ticksPerQuarter > 0, "ticksPerQuarter", "invalid_timebase", "Tick resolution must be positive");
    check(project.sampleRateHz > 0, "sampleRateHz", "invalid_sample_rate", "Sample rate must be positive");
    finite(project.masterGainDb, "masterGainDb");
    if (const auto& key = project.musicalKey) {
        check(project.schemaVersion >= musicalKeyProjectSchema, "musicalKey", "unsupported_musical_key",
            "Musical key requires project schema 5 or newer");
        check(key->root >= 0 && key->root < 12, "musicalKey/root", "invalid_musical_root",
            "Musical key root must be a pitch class from 0 to 11");
        check(validScale(key->scale), "musicalKey/scale", "invalid_scale", "Musical key scale is not supported");
    }

    auto validateTimeMap = [&](const auto& points, const std::string& path) {
        check(!points.empty(), path, "missing_time_map", "Time map must start at tick zero");
        std::int64_t previous = -1;
        for (std::size_t i = 0; i < points.size(); ++i) {
            const auto& point = points[i];
            const auto current = path + "/" + std::to_string(i);
            registerId(point.id, current + "/id");
            check(point.position.value > previous && (i != 0 || point.position.value == 0),
                  current + "/positionTicks", "invalid_time_order", "Time maps must start at zero and increase strictly");
            previous = point.position.value;
        }
    };
    validateTimeMap(project.tempoMap, "tempoMap");
    for (const auto& tempo : project.tempoMap)
        check(std::isfinite(tempo.bpm) && tempo.bpm > 0.0, "tempoMap/" + tempo.id,
              "invalid_tempo", "Tempo must be finite and positive");
    validateTimeMap(project.timeSignatures, "timeSignatures");
    for (const auto& meter : project.timeSignatures)
        check(meter.numerator > 0 && meter.denominator > 0
                  && (meter.denominator & (meter.denominator - 1)) == 0,
              "timeSignatures/" + meter.id, "invalid_meter", "Numerator must be positive and denominator a power of two");

    if (project.barOne.value != 0 && issues.empty()) {
        const auto first = barAt(project, project.barOne);
        const auto seconds = first ? secondsAtTicks(project, project.barOne) : 0.0;
        check(first && first->start == project.barOne && std::isfinite(seconds) && seconds <= 86400,
            "barOneTick", "invalid_bar_origin", "Bar 1 must be at a bar boundary within the arrangement");
    }
    check(project.barOne.value == 0 || project.schemaVersion >= barOriginProjectSchema,
        "barOneTick", "unsupported_bar_origin", "An offset first bar requires project schema 15 or newer");

    check(project.schemaVersion >= 3 || project.markers.empty(), "markers",
          "unsupported_markers", "Timeline markers require project schema 3 or newer");
    for (const auto& [id, marker] : project.markers) {
        const auto path = "markers/" + id;
        registerId(id, path);
        check(!marker.name.empty() && marker.name.size() <= 240, path + "/name", "invalid_marker_name",
              "Marker name must contain 1-240 UTF-8 bytes");
        check(marker.position.value >= 0, path + "/positionTicks", "invalid_marker_position", "Marker position must be nonnegative");
    }

    std::set<Id> orderedTracks;
    for (const auto& id : project.trackOrder) {
        trackExists(id, "trackOrder");
        check(orderedTracks.insert(id).second, "trackOrder", "duplicate_track", "Track order must not contain duplicates");
    }
    check(orderedTracks.size() == project.tracks.size(), "trackOrder", "incomplete_track_order", "Track order must contain every track exactly once");

    check(project.schemaVersion >= trackFolderProjectSchema || project.trackFolders.empty(), "trackFolders",
          "unsupported_track_folders", "Track folders require project schema 8 or newer");
    for (const auto& [id, folder] : project.trackFolders) {
        const auto path = "trackFolders/" + id;
        registerId(id, path);
        check(!folder.name.empty() && folder.name.size() <= 240, path + "/name", "invalid_folder_name",
              "Folder name must contain 1-240 UTF-8 bytes");
        std::set<Id> chain { id };
        auto parent = folder.parentId;
        while (parent) {
            const auto entry = project.trackFolders.find(*parent);
            if (entry == project.trackFolders.end()) {
                check(false, path + "/parentId", "missing_folder", "Parent folder does not exist");
                break;
            }
            if (!chain.insert(*parent).second || chain.size() > maxTrackFolderDepth) {
                check(false, path + "/parentId", "invalid_folder_nesting", "Folders must be acyclic and at most six levels deep");
                break;
            }
            parent = entry->second.parentId;
        }
    }

    auto availablePadBytes = drumSampleBufferBytes;
    std::map<Id, int> pluginOwners;
    std::map<Id, Id> pluginTracks;
    for (const auto& [id, track] : project.tracks) {
        const auto path = "tracks/" + id;
        registerId(id, path);
        check(track.kind == TrackKind::audio || track.kind == TrackKind::midi || track.kind == TrackKind::bus,
              path + "/kind", "invalid_track_kind", "Unknown track kind");
        finite(track.gainDb, path + "/gainDb");
        check(std::isfinite(track.pan) && track.pan >= -1.0 && track.pan <= 1.0,
              path + "/pan", "invalid_pan", "Pan must be in [-1, 1]");
        check(!track.colour || (*track.colour >= 0 && *track.colour < trackColourCount),
              path + "/colour", "invalid_track_colour", "Track colour must be a palette index in [0, 15]");
        check(!track.folderId || project.trackFolders.contains(*track.folderId), path + "/folderId",
              "missing_folder", "Track folder does not exist");
        if (!track.drumPads.empty()) {
            check(project.schemaVersion >= drumPadProjectSchema && track.kind == TrackKind::midi, path + "/drumPads",
                  "invalid_drum_kit", "A drum kit requires a MIDI track and schema 13 or newer");
            for (const auto& [note, pad] : track.drumPads) {
                const auto padPath = path + "/drumPads/" + std::to_string(note);
                check(note >= firstDrumPadNote && note < firstDrumPadNote + drumPadCount, padPath,
                      "invalid_pad_note", "Drum pad note must be between 36 and 51");
                const auto asset = project.assets.find(pad.assetHash);
                check(asset != project.assets.end(), padPath, "missing_asset", "Pad sample does not exist");
                if (asset != project.assets.end() && asset->second.length.value > 0 && asset->second.channels > 0) {
                    check(asset->second.channels <= 2 && asset->second.length.value >= 32, padPath, "drum_sample_format",
                          "패드에는 32샘플 이상의 모노 또는 스테레오 WAV가 필요합니다.");
                    const auto bytesPerFrame = std::int64_t { sizeof(float) } * asset->second.channels;
                    const auto frames = asset->second.length.value;
                    // Each per-channel sampler buffer includes 32 interpolation frames.
                    if (frames > availablePadBytes / bytesPerFrame - 32)
                        check(false, padPath, "drum_kit_memory", "드럼 샘플의 총 재생 버퍼가 256 MiB를 넘습니다.");
                    else
                        availablePadBytes -= (frames + 32) * bytesPerFrame;
                }
                check(!pad.name.empty(), padPath, "missing_pad_name", "Pad sample needs a display name");
            }
        }
        if (track.frozen) {
            const auto frozenPath = path + "/frozen";
            const auto& audio = *track.frozen;
            check(project.schemaVersion >= frozenTrackProjectSchema, frozenPath, "unsupported_frozen_track", "Frozen tracks require schema 12 or newer");
            check(track.kind != TrackKind::bus, frozenPath, "invalid_frozen_track", "Only audio and MIDI tracks can be frozen");
            check(audio.position.value >= 0, frozenPath + "/positionTicks", "invalid_frozen_position", "Frozen audio cannot start before the arrangement");
            check(project.assets.contains(audio.assetHash), frozenPath + "/assetHash", "missing_asset", "Frozen audio asset does not exist");
        }
        for (const auto& pluginId : track.pluginChain) {
            check(project.plugins.contains(pluginId), path + "/pluginChain", "missing_plugin", "Referenced plugin does not exist");
            ++pluginOwners[pluginId];
            pluginTracks.try_emplace(pluginId, id);
        }
    }
    for (const auto& [id, plugin] : project.plugins) {
        const auto path = "plugins/" + id;
        registerId(id, path);
        check(pluginOwners[id] == 1, path, "invalid_plugin_owner", "Plugin must belong to exactly one chain");
        check(plugin.format == PluginFormat::vst3 || plugin.format == PluginFormat::audioUnit,
              path + "/format", "invalid_plugin_format", "Unknown plugin format");
        check(!plugin.identifier.empty(), path + "/identifier", "missing_plugin_identifier", "Plugin identifier is required");
        if (plugin.stateHash) check(isHash(*plugin.stateHash), path + "/stateHash", "invalid_hash", "State must reference a SHA-256 hash");
        const auto validateParameters = [&](const auto& values, std::string_view field) {
            for (const auto& [parameter, value] : values)
                check(!parameter.empty() && std::isfinite(value) && value >= 0.0 && value <= 1.0,
                      path + std::string(field) + parameter, "invalid_parameter", "Plugin parameters use normalized [0, 1] values");
        };
        validateParameters(plugin.parameters, "/parameters/");
        validateParameters(plugin.parameterOverrides, "/parameterOverrides/");
        check(plugin.stateHash || plugin.parameterOverrides.empty(),
              path + "/parameterOverrides", "missing_parameter_base", "Parameter overrides require a plugin state snapshot");
    }

    for (const auto& [hash, asset] : project.assets) {
        check(isHash(hash), "assets/" + hash, "invalid_hash", "Asset keys must be SHA-256 hashes");
        check(asset.sampleRateHz > 0 && asset.channels > 0 && asset.length.value > 0,
              "assets/" + hash, "invalid_asset", "Audio assets must have a positive rate, channel count and sample length");
    }
    const auto audioClip = [&](const AudioClip& clip, const std::string& path) {
        trackExists(clip.trackId, path + "/trackId");
        if (const auto track = project.tracks.find(clip.trackId); track != project.tracks.end())
            check(track->second.kind == TrackKind::audio, path, "invalid_clip_track", "Audio clips require an audio track");
        check(clip.position.value >= 0, path + "/positionTicks", "invalid_position", "Position must not be negative");
        const auto asset = project.assets.find(clip.assetHash);
        check(asset != project.assets.end(), path + "/assetHash", "missing_asset", "Audio asset does not exist");
        check(clip.sourceOffset.value >= 0 && clip.sourceLength.value > 0, path, "invalid_range", "Audio source range is invalid");
        if (asset != project.assets.end())
            check(rangeFits(clip.sourceOffset.value, clip.sourceLength.value, asset->second.length.value),
                  path, "invalid_range", "Audio source range exceeds the asset");
        const auto length = clip.playbackLength().value;
        check(clip.fadeIn.value >= 0 && clip.fadeOut.value >= 0 && clip.fadeIn.value <= length
                  && clip.fadeOut.value <= length - clip.fadeIn.value,
              path, "invalid_fade", "Fades must fit inside the source range");
        if (clip.loop) {
            check(project.schemaVersion >= clipLoopProjectSchema, path + "/loop", "unsupported_clip_loop",
                "Clip loops require project schema 7 or newer");
            check(validClipLoop(clip.sourceLength, *clip.loop), path + "/loop", "invalid_clip_loop",
                "Audio loop must have a valid phase and length");
        }
        finite(clip.gainDb, path + "/gainDb");
        check(project.schemaVersion >= audioSampleProjectSchema || !clip.hasSampleAdjustment(), path,
            "unsupported_sample_adjustment", "Sample tempo and pitch require project schema 6 or newer");
        check(!clip.sourceBpm || (*clip.sourceBpm >= minSampleBpm && *clip.sourceBpm <= maxSampleBpm), path + "/sourceBpm",
            "invalid_sample_bpm", "Sample BPM must be between 20 and 300");
        if (!clip.warp.empty()) {
            const auto warpedPath = path + "/warp";
            const auto first = clip.warp.front();
            check(project.schemaVersion >= manualWarpProjectSchema, warpedPath, "unsupported_warp", "Manual warp requires schema 14 or newer");
            check(clip.warp.size() >= 2 && first.source.value == 0 && first.beat.value == 0, warpedPath,
                  "invalid_warp_start", "Warp must map the start and end of the source file");
            if (asset != project.assets.end())
                check(clip.warp.back().source == asset->second.length, warpedPath, "invalid_warp_end", "Warp must reach the end of the source file");
            for (std::size_t i = 1; i < clip.warp.size(); ++i)
                check(clip.warp[i].source > clip.warp[i - 1].source && clip.warp[i].beat > clip.warp[i - 1].beat, warpedPath,
                      "crossed_warp_markers", "원본 위치와 곡의 박은 이전 마커보다 뒤에 있어야 합니다.");
        }
        check(clip.transposeSemitones >= -maxSampleTranspose && clip.transposeSemitones <= maxSampleTranspose, path + "/transposeSemitones",
            "invalid_sample_transpose", "Sample transposition must be between -48 and 48 semitones");
    };
    for (const auto& [id, clip] : project.audioClips) {
        const auto path = "audioClips/" + id;
        registerId(id, path);
        audioClip(clip, path);
    }

    for (const auto& [id, pattern] : project.patterns) {
        const auto path = "patterns/" + id;
        registerId(id, path);
        check(pattern.length.value > 0, path + "/lengthTicks", "invalid_length", "Pattern length must be positive");
        for (const auto& [noteId, note] : pattern.notes) {
            registerId(noteId, path + "/notes/" + noteId);
            check(rangeFits(note.position.value, note.length.value, pattern.length.value),
                  path + "/notes/" + noteId, "invalid_note_range", "Note must fit inside its pattern");
            check(note.pitch >= 0 && note.pitch <= 127 && note.velocity >= 1 && note.velocity <= 127,
                  path + "/notes/" + noteId, "invalid_midi_value", "Pitch must be 0-127 and note velocity 1-127");
        }
        check(project.schemaVersion >= 2 || pattern.controls.empty(), path + "/controls",
              "unsupported_midi_controls", "MIDI controls require project schema 2 or newer");
        for (const auto& [eventId, event] : pattern.controls) {
            const auto eventPath = path + "/controls/" + eventId;
            registerId(eventId, eventPath);
            check(validMidiControl(event, pattern.length), eventPath, "invalid_midi_control",
                  "MIDI controls must fit their pattern and have valid MIDI values");
        }
    }
    const auto midiClip = [&](const MidiClip& clip, const std::string& path) {
        trackExists(clip.trackId, path + "/trackId");
        if (const auto track = project.tracks.find(clip.trackId); track != project.tracks.end())
            check(track->second.kind == TrackKind::midi, path, "invalid_clip_track", "MIDI clips require a MIDI track");
        check(clip.position.value >= 0, path + "/positionTicks", "invalid_position", "Position must not be negative");
        check(clip.sourceOffset.value >= 0 && clip.length.value > 0, path, "invalid_range", "MIDI source range is invalid");
        if (clip.loop) {
            check(project.schemaVersion >= clipLoopProjectSchema, path + "/loop", "unsupported_clip_loop",
                "Clip loops require project schema 7 or newer");
            check(validClipLoop(clip.length, *clip.loop) && clip.position.value >= 0
                  && clip.loop->length.value <= std::numeric_limits<std::int64_t>::max() - clip.position.value,
                path + "/loop", "invalid_clip_loop", "MIDI loop must have a valid phase and length");
        }
        const auto pattern = project.patterns.find(clip.patternId);
        check(pattern != project.patterns.end(), path, "missing_pattern", "MIDI pattern does not exist");
        if (pattern != project.patterns.end())
            check(rangeFits(clip.sourceOffset.value, clip.length.value, pattern->second.length.value),
                  path, "invalid_range", "MIDI source range exceeds the pattern");
    };
    for (const auto& [id, clip] : project.midiClips) {
        const auto path = "midiClips/" + id;
        registerId(id, path);
        midiClip(clip, path);
    }

    check(project.schemaVersion >= 4 || project.takeGroups.empty(), "takeGroups",
          "unsupported_takes", "Take groups require project schema 4 or newer");
    for (const auto& [id, group] : project.takeGroups) {
        const auto path = "takeGroups/" + id;
        registerId(id, path);
        trackExists(group.trackId, path + "/trackId");
        check((group.audioTakes.size() >= 2 && group.midiTakes.empty())
            || (group.midiTakes.size() >= 2 && group.audioTakes.empty()),
            path, "invalid_take_group", "A take group requires at least two audio takes or two MIDI takes");
        for (const auto& [takeId, clip] : group.audioTakes) {
            const auto takePath = path + "/audioTakes/" + takeId;
            registerId(takeId, takePath);
            check(clip.trackId == group.trackId, takePath, "invalid_take_track", "Take must belong to its group's track");
            audioClip(clip, takePath);
        }
        for (const auto& [takeId, clip] : group.midiTakes) {
            const auto takePath = path + "/midiTakes/" + takeId;
            registerId(takeId, takePath);
            check(clip.trackId == group.trackId, takePath, "invalid_take_track", "Take must belong to its group's track");
            midiClip(clip, takePath);
        }
        if (group.captureGroup || !group.takeOrder.empty()) {
            const std::set<Id> ordered(group.takeOrder.begin(), group.takeOrder.end());
            check(project.schemaVersion >= cycleTakeProjectSchema, path, "unsupported_cycle_takes",
                  "Recorded take ordering requires project schema 9 or newer");
            check(group.captureGroup && isObjectId(*group.captureGroup), path + "/captureGroup",
                  "invalid_capture_group", "Cycle takes require a valid capture group ID");
            check(ordered.size() == group.takeOrder.size() && ordered.size() == group.audioTakes.size() + group.midiTakes.size(),
                  path + "/takeOrder", "invalid_take_order", "Cycle take order must contain each take once");
            for (const auto& take : ordered)
                check(group.audioTakes.contains(take) || group.midiTakes.contains(take),
                      path + "/takeOrder", "invalid_take_order", "Cycle take order references a missing take");
        }
        Ticks end;
        for (std::size_t index = 0; index < group.sections.size(); ++index) {
            const auto& section = group.sections[index];
            const bool hasTake = group.audioTakes.contains(section.takeId) || group.midiTakes.contains(section.takeId);
            const bool bounds = group.audioTakes.contains(section.takeId) || validTakeSection(project, group, section);
            check(hasTake && bounds && section.begin >= end && section.end > section.begin
                && (!section.wholeTake || group.sections.size() == 1),
                path + "/sections/" + std::to_string(index), "invalid_take_section",
                "Sections must reference a take and have valid ordered boundaries");
            end = section.end;
        }
    }

    std::map<Id, int> outputs;
    std::map<Id, std::vector<Id>> adjacency;
    std::set<std::pair<Id, int>> instrumentOutputs;
    for (const auto& [id, route] : project.routes) {
        const auto path = "routes/" + id;
        registerId(id, path);
        trackExists(route.sourceTrackId, path + "/sourceTrackId");
        const bool instrument = route.kind == RouteKind::instrumentOutput;
        check(route.kind == RouteKind::output || route.kind == RouteKind::send || instrument,
              path, "invalid_route_kind", "Unknown route kind");
        check(instrument == route.instrumentOutput.has_value(), path, "invalid_instrument_output", "Instrument output must identify a plugin and bus");
        if (route.instrumentOutput) {
            const auto& output = *route.instrumentOutput;
            const auto plugin = project.plugins.find(output.pluginId);
            const auto track = project.tracks.find(route.sourceTrackId);
            check(project.schemaVersion >= instrumentOutputProjectSchema, path, "unsupported_instrument_output", "Instrument outputs require schema 11 or newer");
            check(track != project.tracks.end() && track->second.kind == TrackKind::midi
                && !track->second.pluginChain.empty() && track->second.pluginChain.front() == output.pluginId
                && plugin != project.plugins.end() && plugin->second.format == PluginFormat::vst3,
                path, "invalid_instrument_output_source", "Instrument output requires the first VST3 on a MIDI track");
            check(track == project.tracks.end() || !track->second.frozen, path, "frozen_instrument_output", "Unfreeze the source before routing another instrument output");
            check(route.destinationTrackId.has_value() && !route.preFader, path, "invalid_instrument_output_target", "Instrument outputs must route directly to a bus");
            check(output.busIndex > 0 && output.busIndex <= maxInstrumentOutputBus, path, "invalid_instrument_output_bus", "Invalid auxiliary output index");
            check(instrumentOutputs.emplace(output.pluginId, output.busIndex).second,
                path, "duplicate_instrument_output", "Each instrument output can feed one bus track");
        }
        if (route.kind == RouteKind::output) {
            ++outputs[route.sourceTrackId];
            check(!route.preFader, path, "invalid_output_route", "Only sends can be pre-fader");
        }
        if (route.destinationTrackId) {
            trackExists(*route.destinationTrackId, path + "/destinationTrackId");
            if (const auto target = project.tracks.find(*route.destinationTrackId); target != project.tracks.end())
                check(target->second.kind == TrackKind::bus, path, "invalid_route_target", "Track destinations must be buses");
            adjacency[route.sourceTrackId].push_back(*route.destinationTrackId);
        }
        finite(route.gainDb, path + "/gainDb");
    }
    for (const auto& [id, track] : project.tracks) {
        (void)track;
        check(outputs[id] == 1, "tracks/" + id, "invalid_output_count", "Every track must have exactly one output route");
    }
    for (const auto& [id, plugin] : project.plugins) {
        if (!plugin.sidechainSource) continue;

        const auto path = "plugins/" + id + "/sidechainSource";
        check(project.schemaVersion >= sidechainProjectSchema, path, "unsupported_sidechain", "Sidechain inputs require schema 10 or newer");
        check(plugin.format == PluginFormat::vst3, path, "invalid_sidechain_plugin", "Sidechain inputs require a VST3 plugin");
        trackExists(*plugin.sidechainSource, path);
        if (const auto owner = pluginTracks.find(id); owner != pluginTracks.end())
            adjacency[*plugin.sidechainSource].push_back(owner->second);
    }
    // Kahn's algorithm avoids recursion for deeply nested imported routing graphs.
    std::map<Id, std::size_t> indegree;
    for (const auto& [id, track] : project.tracks) { (void)track; indegree[id] = 0; }
    for (const auto& [source, targets] : adjacency) {
        if (!indegree.contains(source)) continue;
        for (const auto& target : targets) if (indegree.contains(target)) ++indegree[target];
    }
    std::vector<Id> ready;
    for (const auto& [id, degree] : indegree) if (degree == 0) ready.push_back(id);
    for (std::size_t i = 0; i < ready.size(); ++i)
        for (const auto& target : adjacency[ready[i]])
            if (auto found = indegree.find(target); found != indegree.end() && --found->second == 0) ready.push_back(target);
    check(ready.size() == project.tracks.size(), "routes", "routing_cycle", "Routing must not contain a feedback cycle");

    std::set<std::string> automatedTargets;
    for (const auto& [id, lane] : project.automation) {
        const auto path = "automation/" + id;
        registerId(id, path);
        check(lane.target == AutomationTarget::trackGain || lane.target == AutomationTarget::trackPan
                  || lane.target == AutomationTarget::pluginParameter,
              path, "invalid_automation_target", "Unknown automation target");
        if (lane.target == AutomationTarget::pluginParameter) {
            const auto plugin = project.plugins.find(lane.targetId);
            check(plugin != project.plugins.end() && plugin->second.parameters.contains(lane.parameterId),
                  path, "missing_parameter", "Automation must reference an existing plugin parameter");
        } else {
            trackExists(lane.targetId, path + "/targetId");
            check(lane.parameterId.empty(), path, "unexpected_parameter", "Track automation has no plugin parameter ID");
        }
        const auto targetKey = std::to_string(static_cast<int>(lane.target)) + "/" + lane.targetId + "/" + lane.parameterId;
        check(automatedTargets.insert(targetKey).second, path, "duplicate_automation", "Only one lane may automate a target");
        std::set<std::int64_t> positions;
        for (const auto& [pointId, point] : lane.points) {
            registerId(pointId, path + "/points/" + pointId);
            check(point.position.value >= 0 && positions.insert(point.position.value).second,
                  path + "/points/" + pointId, "invalid_automation_position", "Point positions must be nonnegative and unique within a lane");
            finite(point.value, path + "/points/" + pointId);
            if (lane.target == AutomationTarget::trackPan)
                check(point.value >= -1.0 && point.value <= 1.0, path, "invalid_pan", "Pan automation must be in [-1, 1]");
            if (lane.target == AutomationTarget::pluginParameter)
                check(point.value >= 0.0 && point.value <= 1.0, path, "invalid_parameter", "Plugin automation must be in [0, 1]");
        }
    }
    return issues;
}

}
