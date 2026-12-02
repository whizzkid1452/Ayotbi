#include "RenderPlan.h"
#include "TakeEdit.h"
#include "TimeGrid.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>

namespace ayotbi::project {

double projectEndSeconds(const Project& model)
{
    double end = 0;
    const auto arrangement = playbackClips(model);
    for (const auto& [id, clip] : arrangement.audio) {
        (void) id;
        end = std::max(end, audioClipSecondsAtSample(model, clip, static_cast<long double>(clip.playbackLength().value)));
    }
    for (const auto& [id, clip] : arrangement.midi) {
        (void) id;
        end = std::max(end, secondsAtTicks(model, { clip.position.value + clip.length.value }));
    }
    return end;
}

std::variant<RenderPlan, ValidationIssues> planRender(const Project& model, const RenderSettings& input)
{
    auto issues = validateProject(model);
    if (issues.empty()) {
        if (auto issue = validatePlaybackTimeMap(model))
            issues.push_back(std::move(*issue));
    }

    const auto reject = [&](const char* path, const char* message) { issues.push_back({ path, "render_settings", message }); };
    if (input.sampleRateHz != 44100 && input.sampleRateHz != 48000 && input.sampleRateHz != 96000)
        reject("sampleRateHz", "샘플레이트는 44100, 48000, 96000 Hz 중 선택해주세요.");
    if (input.format != RenderFormat::wav && input.format != RenderFormat::aiff && input.format != RenderFormat::flac)
        reject("format", "WAV, AIFF 또는 FLAC 포맷을 선택해주세요.");
    if (input.bitDepth != 16 && input.bitDepth != 24 && input.bitDepth != 32)
        reject("bitDepth", "16·24비트 PCM 또는 32비트 WAV를 선택해주세요.");
    if (input.format != RenderFormat::wav && input.bitDepth == 32)
        reject("bitDepth", "AIFF와 FLAC은 16·24비트 PCM을 지원합니다.");
    if (input.channels != 1 && input.channels != 2) reject("channels", "모노 또는 스테레오를 선택해주세요.");
    if (input.blockSize != 128 && input.blockSize != 256 && input.blockSize != 512 && input.blockSize != 1024)
        reject("blockSize", "블록 크기는 128, 256, 512, 1024 중 선택해주세요.");
    if (!std::isfinite(input.beginSeconds) || !std::isfinite(input.endSeconds)
        || input.beginSeconds < 0 || input.endSeconds <= input.beginSeconds || input.endSeconds > 86400)
        reject("range", "출력 범위는 0초 이상, 24시간 이하이며 끝이 시작보다 커야 합니다.");
    if (!std::isfinite(input.tailSeconds) || input.tailSeconds < 0 || input.endSeconds + input.tailSeconds > 86400)
        reject("tailSeconds", "잔향은 0초 이상이며, 출력 끝에 더한 시간이 24시간 이하여야 합니다.");
    if (input.dither && input.bitDepth == 32)
        reject("dither", "디더는 정수 PCM 출력에서만 사용할 수 있습니다.");
    if (input.timeoutSeconds < 1 || input.timeoutSeconds > 21600)
        reject("timeoutSeconds", "작업 제한 시간은 1초부터 6시간까지 설정할 수 있습니다.");
    if (!input.includeMix && input.stems.empty()) reject("stems", "내보낼 독립 스템을 선택해주세요.");
    if (input.stems.size() > 64) reject("stems", "한 번에 최대 64개 트랙을 렌더할 수 있습니다.");
    std::set<Id> tracks;
    for (const auto& id : input.stems)
        if (!model.tracks.contains(id) || !tracks.insert(id).second) reject("stems", "트랙이 없거나 중복 선택되었습니다.");
    if (input.mixingStems) {
        const auto source = model.tracks.find(input.mixingStems->sourceTrackId);
        const auto bus = model.tracks.find(input.mixingStems->returnBusId);
        if (source == model.tracks.end() || source->second.kind == TrackKind::bus)
            reject("mixingStems/sourceTrackId", "원음과 처리음을 출력할 오디오·MIDI 트랙을 선택해주세요.");
        if (bus == model.tracks.end() || bus->second.kind != TrackKind::bus)
            reject("mixingStems/returnBusId", "리턴으로 출력할 버스를 선택해주세요.");
        if (!input.stems.empty() || input.normalisePeak)
            reject("mixingStems", "전달용 스템은 별도 파일로 출력하며 원래 신호 레벨을 유지합니다.");
    }
    if (!issues.empty()) return issues;

    RenderPlan result; result.settings = input;
    result.firstFrame = std::llround(input.beginSeconds * input.sampleRateHz);
    const auto mainFrames = std::llround(input.endSeconds * input.sampleRateHz) - result.firstFrame;
    const auto tailFrames = std::llround(input.tailSeconds * input.sampleRateHz);
    result.frames = mainFrames + tailFrames;
    constexpr std::uintmax_t headerAllowance = 65536;
    const auto bytes = static_cast<std::uintmax_t>(result.frames) * input.channels * (input.bitDepth / 8) + headerAllowance;
    if (mainFrames <= 0 || bytes >= 0xffffffffULL) return ValidationIssues { { "range", "render_size", "샘플 단위로 유효한 범위와 4GiB 미만의 출력을 선택해주세요." } };
    result.estimatedBytes = bytes * input.outputCount();
    result.settings.beginSeconds = static_cast<double>(result.firstFrame) / input.sampleRateHz;
    result.settings.endSeconds = static_cast<double>(result.firstFrame + mainFrames) / input.sampleRateHz;
    result.settings.tailSeconds = static_cast<double>(tailFrames) / input.sampleRateHz;
    return result;
}

void isolateRenderRouting(Project& isolated, const Id& id)
{
    if (!isolated.tracks.contains(id)) throw std::invalid_argument("렌더할 트랙이 없습니다.");
    for (auto& [trackId, track] : isolated.tracks) track.solo = trackId == id;

    // The instrument stem carries its main output. Auxiliary stems are selected by their bus tracks.
    std::erase_if(isolated.routes, [&](const auto& entry) {
        const auto& route = entry.second;
        return route.sourceTrackId == id && route.instrumentOutput.has_value();
    });
}

Project isolateRenderTrack(const Project& model, const Id& id)
{
    auto isolated = model;
    isolateRenderRouting(isolated, id);
    return isolated;
}

Project isolateMixingStem(const Project& model, const Id& id)
{
    auto isolated = isolateRenderTrack(model, id);
    if (!isolated.tracks.at(id).enabled) {
        // A disabled solo target otherwise leaves the routing engine with no solo selection.
        for (auto& [trackId, track] : isolated.tracks) {
            (void) trackId;
            track.muted = true;
        }
    }

    std::erase_if(isolated.routes, [&](const auto& entry) {
        return entry.second.sourceTrackId == id && entry.second.kind != RouteKind::output;
    });
    for (auto& [routeId, route] : isolated.routes) {
        (void) routeId;
        if (route.sourceTrackId == id) route = Route { id, {} };
    }
    isolated.masterGainDb = 0.0;
    return isolated;
}

}
