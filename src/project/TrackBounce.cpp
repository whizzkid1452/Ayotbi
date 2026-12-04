#include "TrackBounce.h"

#include "TakeEdit.h"
#include "TimeGrid.h"

#include <algorithm>
#include <set>

namespace ayotbi::project {
namespace {

ValidationIssues problem(const Id& track, const char* code, const char* message)
{
    return { { "tracks/" + track, code, message } };
}

}

TrackRenderPlan planPreFaderRender(const Project& source, const Id& id)
{
    const auto track = source.tracks.find(id);
    if (track == source.tracks.end() || track->second.kind == TrackKind::bus)
        return problem(id, "bounce_track", "클립이 들어 있는 오디오 또는 MIDI 트랙을 선택해주세요.");

    if (track->second.frozen)
        return problem(id, "bounce_frozen", "트랙 고정을 해제한 뒤 다시 시도해주세요.");

    if (std::ranges::any_of(source.routes, [&](const auto& entry) {
        const auto& route = entry.second;
        return route.sourceTrackId == id && route.instrumentOutput.has_value();
    }))
        return problem(id, "bounce_multi_output", "보조 출력이 연결된 악기는 출력별로 렌더해야 합니다. 먼저 보조 출력을 해제해주세요.");

    const auto arrangement = arrangementClips(source);
    std::optional<Ticks> first;
    double end = 0.0;
    const auto extend = [&](Ticks position, double endSeconds) {
        first = first ? std::min(*first, position) : position;
        end = std::max(end, endSeconds);
    };

    for (const auto& [clipId, clip] : arrangement.audio) {
        (void)clipId;
        if (clip.trackId == id) extend(clip.position, audioClipSecondsAtSample(source, clip, static_cast<long double>(clip.playbackLength().value)));
    }
    for (const auto& [clipId, clip] : arrangement.midi) {
        (void)clipId;
        if (clip.trackId == id) extend(clip.position, secondsAtTicks(source, { clip.position.value + clip.length.value }));
    }
    if (!first)
        return problem(id, "bounce_empty", "바운스할 편곡 클립이 없습니다.");

    auto isolated = isolateRenderTrack(source, id);
    auto& solo = isolated.tracks.at(id);
    solo.enabled = true;
    solo.muted = false;
    solo.gainDb = 0.0;
    solo.pan = 0.0;
    isolated.masterGainDb = 0.0;
    std::erase_if(isolated.automation, [&](const auto& entry) {
        const auto& lane = entry.second;
        return lane.target != AutomationTarget::pluginParameter && lane.targetId == id;
    });

    std::erase_if(isolated.routes, [&](const auto& entry) {
        const auto& route = entry.second;
        return route.sourceTrackId == id && route.kind != RouteKind::output;
    });
    for (auto& [routeId, route] : isolated.routes) {
        (void)routeId;
        if (route.sourceTrackId == id) route = Route { id, {} };
    }

    RenderSettings settings;
    settings.bitDepth = 32;
    if (source.sampleRateHz == 44100 || source.sampleRateHz == 96000) settings.sampleRateHz = source.sampleRateHz;
    settings.beginSeconds = secondsAtTicks(source, *first);
    settings.endSeconds = end;
    auto render = planRender(isolated, settings);
    if (auto* issues = std::get_if<ValidationIssues>(&render)) return std::move(*issues);

    return PreFaderRender { std::move(isolated), std::get<RenderPlan>(std::move(render)), *first };
}

ClipEditPlan applyTrackFreeze(const Project& source, const Project& renderedSource, const RenderedTrack& result)
{
    const auto found = source.tracks.find(result.track);
    if (found == source.tracks.end() || found->second.kind == TrackKind::bus || found->second.frozen)
        return problem(result.track, "freeze_track", "고정할 오디오 또는 MIDI 트랙을 선택해주세요.");

    const auto existing = source.assets.find(result.hash);
    if (existing != source.assets.end() && existing->second != result.asset)
        return problem(result.track, "freeze_asset", "고정된 오디오 파일 정보가 일치하지 않습니다.");

    Apply edit;
    if (existing == source.assets.end())
        edit.commands.emplace_back(Put<AudioAsset> { result.hash, result.asset });

    auto track = found->second;
    track.frozen = FrozenTrackAudio { result.hash, result.position };
    for (const auto& id : track.pluginChain) {
        const auto& captured = renderedSource.plugins.at(id);
        if (captured == source.plugins.at(id)) continue;

        Put<Plugin> state { id, captured, PutMode::replace };
        edit.commands.emplace_back(state);
        edit.pluginUndoStates.push_back(std::move(state));
    }
    edit.commands.emplace_back(Put<Track> { result.track, std::move(track), PutMode::replace });
    return edit;
}

ClipEditPlan applyTrackBounce(const Project& source, const Project& renderedSource, const std::vector<RenderedTrack>& tracks)
{
    Apply edit;
    std::set<Id> ids;
    std::map<std::string, AudioAsset> generated;
    for (const auto& bounce : tracks) {
        const auto it = source.tracks.find(bounce.track);
        if (it == source.tracks.end() || it->second.kind == TrackKind::bus || !ids.insert(bounce.track).second)
            return problem(bounce.track, "bounce_track", "바운스할 트랙이 사라졌거나 중복 선택되었습니다.");

        auto track = it->second;
        for (const auto& id : track.pluginChain) {
            edit.pluginUndoStates.push_back({ id, renderedSource.plugins.at(id), PutMode::replace });
            edit.commands.emplace_back(Erase<Plugin> { id });
        }
        track.pluginChain.clear();
        track.kind = TrackKind::audio;
        edit.commands.emplace_back(Put<Track> { bounce.track, std::move(track), PutMode::replace });
        const auto existing = source.assets.find(bounce.hash);
        const auto [stored, inserted] = generated.try_emplace(bounce.hash, bounce.asset);
        if (existing == source.assets.end() && inserted)
            edit.commands.emplace_back(Put<AudioAsset> { bounce.hash, bounce.asset });

        const auto& asset = existing == source.assets.end() ? stored->second : existing->second;
        if (asset != bounce.asset)
            return problem(bounce.track, "bounce_asset", "바운스 파일의 오디오 메타데이터가 일치하지 않습니다.");

        AudioClip clip;
        clip.trackId = bounce.track;
        clip.assetHash = bounce.hash;
        clip.position = bounce.position;
        clip.sourceLength = asset.length;
        edit.commands.emplace_back(Put<AudioClip> { bounce.clip, std::move(clip) });
    }

    for (const auto& [id, clip] : source.audioClips)
        if (ids.contains(clip.trackId)) edit.commands.emplace_back(Erase<AudioClip> { id });
    for (const auto& [id, clip] : source.midiClips)
        if (ids.contains(clip.trackId)) edit.commands.emplace_back(Erase<MidiClip> { id });
    for (const auto& [id, group] : source.takeGroups)
        if (ids.contains(group.trackId)) edit.commands.emplace_back(Erase<TakeGroup> { id });

    std::set<Id> removedPlugins;
    for (const auto& plugin : edit.pluginUndoStates) removedPlugins.insert(plugin.id);
    for (const auto& [id, lane] : source.automation)
        if (lane.target == AutomationTarget::pluginParameter && removedPlugins.contains(lane.targetId))
            edit.commands.emplace_back(Erase<AutomationLane> { id });

    return edit;
}

}
