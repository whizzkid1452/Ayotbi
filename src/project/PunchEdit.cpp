#include "PunchEdit.h"

#include "AudioClipEdit.h"

#include <algorithm>
#include <cmath>

namespace ayotbi::project {
namespace {

ValidationIssues failure(const Id& track, const char* code, const char* message)
{
    return { { "tracks/" + track, code, message } };
}

template<class Clip>
void removeRange(const Project& project, const Id& track, PunchRange range, const std::map<Id, Clip>& clips,
    const std::function<Id()>& newId, Apply& edit)
{
    for (const auto& [id, clip] : clips) {
        if (clip.trackId != track) continue;

        const auto span = clipTickRange(project, clip);
        if (!span || span->end <= range.begin || range.end <= span->begin) continue;

        auto left = sliceClip(project, clip, { span->begin, range.begin });
        auto right = sliceClip(project, clip, { range.end, span->end });
        if (left) {
            edit.commands.push_back(Put<Clip> { id, std::move(*left), PutMode::replace });
            if (right) edit.commands.push_back(Put<Clip> { newId(), std::move(*right) });
        } else if (right) {
            edit.commands.push_back(Put<Clip> { id, std::move(*right), PutMode::replace });
        } else {
            edit.commands.push_back(Erase<Clip> { id });
        }
    }
}

void removeCompRange(const Project& project, const Id& track, PunchRange range, Apply& edit)
{
    for (const auto& [id, group] : project.takeGroups) {
        if (group.trackId != track) continue;

        auto remaining = group;
        remaining.sections.clear();
        bool changed = false;
        for (const auto& section : group.sections) {
            const auto original = takeRange(project, group, section.takeId);
            if (!original) continue;

            const auto begin = section.wholeTake ? original->begin : section.begin;
            const auto end = section.wholeTake ? original->end : section.end;
            if (end <= range.begin || range.end <= begin) {
                remaining.sections.push_back(section);
                continue;
            }

            changed = true;
            if (begin < range.begin) remaining.sections.push_back({ section.takeId, begin, range.begin });
            if (range.end < end) remaining.sections.push_back({ section.takeId, range.end, end });
        }
        if (changed) edit.commands.push_back(Put<TakeGroup> { id, std::move(remaining), PutMode::replace });
    }
}

}

bool validPunchRange(const Project& project, PunchRange range)
{
    if (range.begin.value < 0 || range.end <= range.begin) return false;

    const auto begin = secondsAtTicks(project, range.begin);
    const auto end = secondsAtTicks(project, range.end);
    return std::isfinite(begin) && std::isfinite(end) && end > begin && end <= 86400;
}

ClipEditPlan planPunchReplacement(const Project& project, const Id& trackId, PunchRange covered, Apply capture,
    const std::function<Id()>& newId)
{
    const auto track = project.tracks.find(trackId);
    if (!validPunchRange(project, covered) || track == project.tracks.end() || track->second.kind == TrackKind::bus)
        return failure(trackId, "invalid_punch_range", "펀치 범위와 녹음 트랙을 확인해주세요.");

    removeRange(project, trackId, covered, project.audioClips, newId, capture);
    removeRange(project, trackId, covered, project.midiClips, newId, capture);
    removeCompRange(project, trackId, covered, capture);
    return capture;
}

std::variant<Apply, ValidationIssues> planPunchRecording(const Project& project, const Id& trackId, PunchRange range,
    Apply capture, const std::function<Id()>& newId)
{
    const auto track = project.tracks.find(trackId);
    if (!validPunchRange(project, range) || track == project.tracks.end() || track->second.kind == TrackKind::bus)
        return failure(trackId, "invalid_punch_range", "펀치 범위와 녹음 트랙을 확인해주세요.");

    auto media = project;
    for (const auto& command : capture.commands)
        if (const auto* asset = std::get_if<Put<AudioAsset>>(&command)) media.assets.try_emplace(asset->id, asset->value);

    std::optional<TakeRange> recorded;
    for (auto& command : capture.commands) {
        if (auto* audio = std::get_if<Put<AudioClip>>(&command)) {
            if (recorded || audio->value.trackId != trackId || audio->mode != PutMode::create || track->second.kind != TrackKind::audio)
                return failure(trackId, "invalid_punch_take", "펀치는 한 트랙의 녹음 한 개만 적용합니다.");

            const auto asset = media.assets.find(audio->value.assetHash);
            if (asset == media.assets.end() || asset->second.sampleRateHz <= 0)
                return failure(trackId, "missing_punch_audio", "펀치 녹음의 오디오 자산을 찾을 수 없습니다.");

            const auto rate = asset->second.sampleRateHz;
            const auto actualEnd = secondsAtTicks(media, audio->value.position)
                + static_cast<double>(audio->value.sourceLength.value) / rate;
            auto end = ticksAtSeconds(media, actualEnd);
            if (end && secondsAtTicks(media, *end) > actualEnd + 0.5 / rate) --end->value;
            const auto coveredEnd = end ? std::min(*end, range.end) : range.begin;
            auto clipped = sliceClip(media, audio->value, { range.begin, coveredEnd });
            if (!clipped) return failure(trackId, "empty_punch_take", "지정 구간 안에 녹음된 오디오가 없습니다.");

            const auto seconds = secondsAtTicks(media, coveredEnd) - secondsAtTicks(media, clipped->position);
            const auto maxSamples = static_cast<std::int64_t>(std::llround(seconds * rate));
            if (maxSamples <= 0) return failure(trackId, "empty_punch_take", "펀치 구간에 등록할 오디오 샘플이 없습니다.");

            clipped->sourceLength.value = std::min(clipped->sourceLength.value, maxSamples);
            clipped->fadeIn.value = std::min(clipped->fadeIn.value, clipped->sourceLength.value);
            clipped->fadeOut.value = std::min(clipped->fadeOut.value, clipped->sourceLength.value - clipped->fadeIn.value);
            audio->value = *clipped;
            recorded = TakeRange { clipped->position, coveredEnd };
        } else if (auto* midi = std::get_if<Put<MidiClip>>(&command)) {
            if (recorded || midi->value.trackId != trackId || midi->mode != PutMode::create || track->second.kind != TrackKind::midi)
                return failure(trackId, "invalid_punch_take", "펀치는 한 트랙의 녹음 한 개만 적용합니다.");

            const auto clipped = sliceClip(project, midi->value, { range.begin, range.end });
            if (!clipped) return failure(trackId, "empty_punch_take", "지정 구간 안에 녹음된 MIDI가 없습니다.");
            const auto pattern = std::find_if(capture.commands.begin(), capture.commands.end(), [&](const auto& item) {
                const auto* put = std::get_if<Put<Pattern>>(&item);
                return put && put->id == clipped->patternId;
            });
            if (pattern == capture.commands.end())
                return failure(trackId, "missing_punch_pattern", "펀치 녹음의 MIDI 패턴을 찾을 수 없습니다.");

            const auto& content = std::get<Put<Pattern>>(*pattern).value;
            const auto begin = clipped->sourceOffset.value;
            const auto end = begin + clipped->length.value;
            const bool hasNotes = std::any_of(content.notes.begin(), content.notes.end(), [&](const auto& entry) {
                const auto& note = entry.second;
                return note.position.value < end && begin < note.position.value + note.length.value;
            });
            const bool hasControls = std::any_of(content.controls.begin(), content.controls.end(), [&](const auto& entry) {
                const auto position = entry.second.position.value;
                return begin <= position && position < end;
            });
            if (!hasNotes && !hasControls)
                return failure(trackId, "empty_punch_take", "지정 구간 안에 녹음된 MIDI 이벤트가 없습니다.");

            midi->value = *clipped;
            recorded = clipTickRange(project, midi->value);
        } else if (!std::holds_alternative<Put<AudioAsset>>(command) && !std::holds_alternative<Put<Pattern>>(command)) {
            return failure(trackId, "invalid_punch_command", "펀치 녹음에는 녹음 자산과 클립만 포함할 수 있습니다.");
        }
    }
    if (!recorded || recorded->begin < range.begin || recorded->end > range.end)
        return failure(trackId, "invalid_punch_take", "완료된 녹음이 펀치 범위를 벗어났습니다.");

    return planPunchReplacement(project, trackId, { recorded->begin, recorded->end }, std::move(capture), newId);
}

}
