#include "ClipConsolidation.h"
#include "AudioClipEdit.h"
#include "ClipLoop.h"
#include "MidiEdit.h"

#include <algorithm>
#include <limits>

namespace ayotbi::project {
namespace {

ValidationIssues failure(const char* code, const char* message)
{
    return { { "clips", code, message } };
}

ConsolidationPlan planMidi(const Project& project, const std::set<Id>& selection, const Id& track,
    Ticks first, Ticks last, Apply removal, const std::function<Id()>& newId)
{
    const auto resultClip = newId();
    const auto resultPattern = newId();
    Pattern combined { { last.value - first.value }, {} };
    int controllerOrder = 0;

    for (const auto& id : selection) {
        const auto& clip = project.midiClips.at(id);
        const auto& pattern = project.patterns.at(clip.patternId);
        const auto destination = clip.position.value - first.value;
        visitClipWindows(clip.length, clip.loop, [&](const ClipWindow<Ticks>& window) {
            const Ticks source { clip.sourceOffset.value + window.source.value };
            const auto offset = destination + window.playback.value;
            for (const auto& [noteId, note] : pattern.notes) {
                (void)noteId;
                const auto begin = std::max(note.position.value, source.value);
                const auto end = std::min(note.position.value + note.length.value, source.value + window.length.value);
                if (begin >= end) continue;

                auto copied = note;
                copied.position = { offset + (begin - source.value) };
                copied.length = { end - begin };
                const auto id = resultPattern + "-note-" + std::to_string(combined.notes.size());
                combined.notes.emplace(id, copied);
            }
            for (auto event : sliceMidiControls(pattern, source, window.length)) {
                event.position.value += offset;
                event.order = controllerOrder++;
                combined.controls.emplace(resultPattern + "-control-" + std::to_string(event.order), event);
            }
        });
    }

    const auto length = combined.length;
    removal.commands.push_back(Put<Pattern> { resultPattern, std::move(combined) });
    removal.commands.push_back(Put<MidiClip> { resultClip, { track, resultPattern, first, {}, length } });

    return MidiConsolidation { std::move(removal), resultClip };
}

ConsolidationPlan planAudio(const Project& project, const std::set<Id>& selection, const Id& track,
    Ticks first, double last, const std::function<Id()>& newId)
{
    Project render;
    render.schemaVersion = project.schemaVersion;
    render.id = project.id;
    render.name = project.name;
    render.ticksPerQuarter = project.ticksPerQuarter;
    render.sampleRateHz = project.sampleRateHz;
    render.tempoMap = project.tempoMap;
    render.timeSignatures = project.timeSignatures;
    render.trackOrder = { track };
    Track renderedTrack;
    renderedTrack.name = project.tracks.at(track).name;
    render.tracks.emplace(track, std::move(renderedTrack));
    for (const auto& [id, route] : project.routes)
        if (route.sourceTrackId == track && route.kind == RouteKind::output)
            render.routes.emplace(id, Route { track, {}, RouteKind::output });

    for (const auto& id : selection) {
        const auto& clip = project.audioClips.at(id);
        render.assets.try_emplace(clip.assetHash, project.assets.at(clip.assetHash));
        render.audioClips.emplace(id, clip);
    }

    RenderSettings settings;
    settings.beginSeconds = secondsAtTicks(project, first);
    settings.endSeconds = last;
    settings.bitDepth = 32;
    if (project.sampleRateHz == 44100 || project.sampleRateHz == 96000) settings.sampleRateHz = project.sampleRateHz;
    auto plan = planRender(render, settings);
    if (auto* issues = std::get_if<ValidationIssues>(&plan)) return std::move(*issues);

    return AudioConsolidation { std::move(render), std::get<RenderPlan>(std::move(plan)), selection, newId(), track, first };
}

}

ConsolidationPlan planClipConsolidation(const Project& project, const std::set<Id>& selection, const std::function<Id()>& newId)
{
    if (selection.empty()) return failure("empty_selection", "통합할 클립을 선택해주세요.");

    const bool audio = project.audioClips.contains(*selection.begin());
    Id track;
    Ticks first { std::numeric_limits<std::int64_t>::max() };
    Ticks last;
    double audioEnd = 0.0;
    for (const auto& id : selection) {
        if (audio) {
            const auto found = project.audioClips.find(id);
            if (found == project.audioClips.end()) return failure("mixed_clip_selection", "오디오 또는 MIDI 클립만 선택해주세요.");

            const auto& clip = found->second;
            if (track.empty()) track = clip.trackId;
            if (track != clip.trackId) return failure("mixed_tracks", "같은 트랙에서 통합할 클립을 선택해주세요.");

            first = std::min(first, clip.position);
            audioEnd = std::max(audioEnd, audioClipSecondsAtSample(project, clip, static_cast<long double>(clip.playbackLength().value)));
        } else {
            const auto found = project.midiClips.find(id);
            if (found == project.midiClips.end()) return failure("mixed_clip_selection", "오디오 또는 MIDI 클립만 선택해주세요.");

            const auto& clip = found->second;
            if (track.empty()) track = clip.trackId;
            if (track != clip.trackId) return failure("mixed_tracks", "같은 트랙에서 통합할 클립을 선택해주세요.");

            const auto duration = clip.playbackLength().value;
            if (duration > std::numeric_limits<std::int64_t>::max() - clip.position.value)
                return failure("invalid_range", "통합 구간이 너무 깁니다.");

            first = std::min(first, clip.position);
            last = std::max(last, Ticks { clip.position.value + duration });
        }
    }
    if (audio) return planAudio(project, selection, track, first, audioEnd, newId);

    auto removal = planDeleteClips(project, selection);
    if (auto* issues = std::get_if<ValidationIssues>(&removal)) return std::move(*issues);

    return planMidi(project, selection, track, first, last, std::get<Apply>(std::move(removal)), newId);
}

ClipEditPlan finishAudioConsolidation(const Project& project, const AudioConsolidation& plan, const std::string& hash)
{
    const auto& format = plan.renderPlan.settings;
    AudioAsset asset { format.sampleRateHz, format.channels, { plan.renderPlan.frames } };
    auto replacement = planDeleteClips(project, plan.selection);
    if (auto* edit = std::get_if<Apply>(&replacement)) {
        if (const auto previous = project.assets.find(hash); previous != project.assets.end()) {
            if (previous->second != asset) return failure("asset_metadata", "통합한 WAV의 메타데이터가 기존 자산과 다릅니다.");
        } else {
            edit->commands.push_back(Put<AudioAsset> { hash, asset });
        }
        edit->commands.push_back(Put<AudioClip> { plan.resultClip, { plan.track, hash, plan.position, {}, asset.length, {}, {}, 0.0, {} } });
    }
    return replacement;
}

}
