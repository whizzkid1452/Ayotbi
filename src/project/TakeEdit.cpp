#include "TakeEdit.h"

#include <iterator>
#include "ClipLoop.h"

#include "AudioClipEdit.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace ayotbi::project {
namespace {

TakeEditResult failure(const Id& id, const char* code, const char* message)
{
    return ValidationIssues { { "takeGroups/" + id, code, message } };
}

std::optional<TakeRange> audioRange(const Project& project, const AudioClip& clip)
{
    const auto asset = project.assets.find(clip.assetHash);
    if (asset == project.assets.end() || asset->second.sampleRateHz <= 0 || clip.sourceLength.value <= 0
        || clip.position.value < 0 || clip.position.value == std::numeric_limits<std::int64_t>::max()) return {};

    const auto stop = audioClipSecondsAtSample(project, clip, static_cast<long double>(clip.playbackLength().value));
    auto end = ticksAtSeconds(project, stop);
    if (!end) return {};

    if (secondsAtTicks(project, *end) < stop - 0.5 / asset->second.sampleRateHz) ++end->value;
    return TakeRange { clip.position, { std::max(clip.position.value + 1, end->value) } };
}

std::int64_t sampleAt(const Project& project, const AudioClip& clip, const TakeRange& range, Ticks tick)
{
    if (tick == range.begin) return 0;
    const auto length = clip.playbackLength().value;
    if (tick == range.end) return length;

    const auto value = std::round(audioClipSampleAtSeconds(project, clip, secondsAtTicks(project, tick)));
    if (value <= 0) return 0;
    if (value >= static_cast<long double>(length)) return length;
    return static_cast<std::int64_t>(value);
}

TakeEditResult createGroup(const Project& project, const CreateTakeGroup& create)
{
    if (create.clips.size() < 2 || !create.clips.contains(create.primary) || !isObjectId(create.groupId))
        return failure(create.groupId, "invalid_take_selection", "같은 트랙에서 겹치는 클립을 두 개 이상 선택해주세요.");

    TakeGroup group;
    Apply edit;
    TakeRange overlap { {}, { std::numeric_limits<std::int64_t>::max() } };
    for (const auto& id : create.clips) {
        Id track;
        if (const auto audio = project.audioClips.find(id); audio != project.audioClips.end()) {
            track = audio->second.trackId;
            group.audioTakes.emplace(id, audio->second);
            edit.commands.push_back(Erase<AudioClip> { id });
        } else if (const auto midi = project.midiClips.find(id); midi != project.midiClips.end()) {
            track = midi->second.trackId;
            group.midiTakes.emplace(id, midi->second);
            edit.commands.push_back(Erase<MidiClip> { id });
        } else {
            return failure(create.groupId, "missing_take", "선택한 클립을 찾을 수 없습니다.");
        }
        if (group.trackId.empty()) group.trackId = track;
        if (group.trackId != track || (!group.audioTakes.empty() && !group.midiTakes.empty()))
            return failure(create.groupId, "mixed_takes", "같은 트랙의 같은 종류 클립으로 테이크를 구성해주세요.");

        const auto range = takeRange(project, group, id);
        if (!range) return failure(create.groupId, "invalid_take_range", "클립의 재생 범위를 계산하지 못했습니다.");

        overlap.begin = std::max(overlap.begin, range->begin);
        overlap.end = std::min(overlap.end, range->end);
    }
    if (overlap.begin >= overlap.end)
        return failure(create.groupId, "non_overlapping_takes", "테이크가 같은 위치를 일부 공유해야 합니다.");

    const auto primary = *takeRange(project, group, create.primary);
    group.sections.push_back({ create.primary, primary.begin, primary.end, true });
    edit.commands.push_back(Put<TakeGroup> { create.groupId, std::move(group) });
    return edit;
}

}

std::optional<TakeRange> clipTickRange(const Project& project, const AudioClip& clip)
{
    return audioRange(project, clip);
}

std::optional<TakeRange> clipTickRange(const Project&, const MidiClip& clip)
{
    const auto length = clip.playbackLength().value;
    if (clip.position.value < 0 || length <= 0
        || length > std::numeric_limits<std::int64_t>::max() - clip.position.value) return {};

    return TakeRange { clip.position, { clip.position.value + length } };
}

std::optional<TakeRange> takeRange(const Project& project, const TakeGroup& group, const Id& id)
{
    if (const auto found = group.audioTakes.find(id); found != group.audioTakes.end()) return clipTickRange(project, found->second);
    if (const auto found = group.midiTakes.find(id); found != group.midiTakes.end()) return clipTickRange(project, found->second);
    return {};
}

std::optional<AudioClip> sliceClip(const Project& project, const AudioClip& original, TakeRange requested)
{
    const auto range = clipTickRange(project, original);
    if (!range) return {};

    const auto begin = std::max(requested.begin, range->begin);
    const auto end = std::min(requested.end, range->end);
    if (begin >= end) return {};

    const auto first = sampleAt(project, original, *range, begin);
    const auto last = sampleAt(project, original, *range, end);
    if (first >= last) return {};

    auto clip = original;
    clip.position = begin;
    const auto duration = last - first;
    if (original.loop) {
        clip.loop = sliceClipLoop(original.sourceLength, *original.loop, Samples { first }, Samples { duration });
    } else {
        clip.sourceOffset.value += first;
        clip.sourceLength.value = duration;
    }
    clip.fadeIn.value = first == 0 ? std::min(clip.fadeIn.value, duration) : 0;
    clip.fadeOut.value = last == original.playbackLength().value
        ? std::min(clip.fadeOut.value, duration - clip.fadeIn.value) : 0;
    return clip;
}

std::optional<MidiClip> sliceClip(const Project& project, const MidiClip& original, TakeRange requested)
{
    const auto range = clipTickRange(project, original);
    if (!range) return {};

    const auto begin = std::max(requested.begin, range->begin);
    const auto end = std::min(requested.end, range->end);
    if (begin >= end) return {};

    auto clip = original;
    const Ticks offset { begin.value - range->begin.value };
    const Ticks duration { end.value - begin.value };
    clip.position = begin;
    if (original.loop) {
        clip.loop = sliceClipLoop(original.length, *original.loop, offset, duration);
    } else {
        clip.sourceOffset.value += offset.value;
        clip.length = duration;
    }
    return clip;
}

bool validTakeSection(const Project& project, const TakeGroup& group, const TakeSection& section)
{
    const auto range = takeRange(project, group, section.takeId);
    if (!range || section.begin < range->begin || section.end > range->end || section.begin >= section.end) return false;

    if (const auto audio = group.audioTakes.find(section.takeId); audio != group.audioTakes.end())
        return sampleAt(project, audio->second, *range, section.begin) < sampleAt(project, audio->second, *range, section.end);

    return true;
}

bool usedByTake(const Project& project, const Id& patternId)
{
    for (const auto& [id, group] : project.takeGroups) {
        (void)id;
        for (const auto& [takeId, clip] : group.midiTakes) {
            (void)takeId;
            if (clip.patternId == patternId) return true;
        }
    }
    return false;
}

bool isTakeObjectId(const Project& project, const Id& id)
{
    if (project.takeGroups.contains(id)) return true;

    return std::any_of(project.takeGroups.begin(), project.takeGroups.end(), [&](const auto& entry) {
        return entry.second.audioTakes.contains(id) || entry.second.midiTakes.contains(id);
    });
}

std::optional<RecordedTakeSelection> groupMidiCycle(Apply& edit, TakeRange loop, const Id& groupId)
{
    TakeGroup group;
    Id selected;
    for (const auto& command : edit.commands) {
        const auto* clip = std::get_if<Put<MidiClip>>(&command);
        if (!clip) continue;

        group.trackId = clip->value.trackId;
        group.takeOrder.push_back(clip->id);
        group.midiTakes.emplace(clip->id, clip->value);
        if (selected.empty() || clip->value.length.value == loop.end.value - loop.begin.value) selected = clip->id;
    }
    if (selected.empty()) return {};
    if (group.takeOrder.size() == 1) return RecordedTakeSelection { group.trackId, selected, {} };

    const RecordedTakeSelection selection { group.trackId, selected, groupId };
    const auto end = Ticks { loop.begin.value + group.midiTakes.at(selected).length.value };
    group.captureGroup = groupId;
    group.sections.push_back({ selected, loop.begin, end, true });
    std::erase_if(edit.commands, [](const auto& command) { return std::holds_alternative<Put<MidiClip>>(command); });
    edit.commands.emplace_back(Put<TakeGroup> { groupId, std::move(group) });
    return selection;
}

TakeEditResult planTakeEdit(const Project& project, const TakeEdit& edit)
{
    return std::visit([&](const auto& operation) -> TakeEditResult {
        using Operation = std::decay_t<decltype(operation)>;
        if constexpr (std::is_same_v<Operation, CreateTakeGroup>) {
            return createGroup(project, operation);
        } else {
            const auto found = project.takeGroups.find(operation.groupId);
            if (found == project.takeGroups.end())
                return failure(operation.groupId, "missing_take_group", "테이크 그룹을 찾을 수 없습니다.");

            auto group = found->second;
            if constexpr (std::is_same_v<Operation, DissolveTakeGroup>) {
                Apply result { { Erase<TakeGroup> { operation.groupId } } };
                for (const auto& [id, clip] : group.audioTakes) result.commands.push_back(Put<AudioClip> { id, clip });
                for (const auto& [id, clip] : group.midiTakes) result.commands.push_back(Put<MidiClip> { id, clip });
                return result;
            } else {
                if constexpr (std::is_same_v<Operation, UseWholeTake>) {
                    const auto range = takeRange(project, group, operation.takeId);
                    if (!range) return failure(operation.groupId, "missing_take", "선택한 테이크를 찾을 수 없습니다.");

                    group.sections = { { operation.takeId, range->begin, range->end, true } };
                } else {
                    const auto& selected = operation.section;
                    if (selected.wholeTake || !validTakeSection(project, group, selected))
                        return failure(operation.groupId, "invalid_take_range", "구간이 선택한 테이크 안에 있어야 합니다.");

                    std::vector<TakeSection> sections { selected };
                    for (auto section : group.sections) {
                        if (section.wholeTake) {
                            const auto range = *takeRange(project, group, section.takeId);
                            section = { section.takeId, range.begin, range.end };
                        }
                        if (section.end <= selected.begin || selected.end <= section.begin) {
                            sections.push_back(section);
                            continue;
                        }
                        if (section.begin < selected.begin) sections.push_back({ section.takeId, section.begin, selected.begin });
                        if (selected.end < section.end) sections.push_back({ section.takeId, selected.end, section.end });
                    }
                    std::sort(sections.begin(), sections.end(), [](const auto& a, const auto& b) { return a.begin < b.begin; });

                    group.sections.clear();
                    for (const auto& section : sections) {
                        if (!group.sections.empty() && group.sections.back().takeId == section.takeId && group.sections.back().end == section.begin)
                            group.sections.back().end = section.end;
                        else
                            group.sections.push_back(section);
                    }
                }
                return Apply { { Put<TakeGroup> { operation.groupId, std::move(group), PutMode::replace } } };
            }
        }
    }, edit);
}

std::vector<Id> linkedTakeGroups(const Project& project, const Id& groupId)
{
    const auto current = project.takeGroups.find(groupId);
    if (current == project.takeGroups.end() || !current->second.captureGroup) return {};

    std::vector<Id> result;
    for (const auto& [id, group] : project.takeGroups)
        if (group.captureGroup == current->second.captureGroup) result.push_back(id);

    return result;
}

TakeEditResult planLinkedCompEdit(const Project& project, const TakeEdit& edit)
{
    const auto* whole = std::get_if<UseWholeTake>(&edit);
    const auto* range = std::get_if<ReplaceCompRange>(&edit);
    if (!whole && !range) return planTakeEdit(project, edit);

    const auto& groupId = whole ? whole->groupId : range->groupId;
    const auto ids = linkedTakeGroups(project, groupId);
    if (ids.size() < 2) return planTakeEdit(project, edit);

    const auto& original = project.takeGroups.at(groupId);
    const auto& takeId = whole ? whole->takeId : range->section.takeId;
    const auto take = std::ranges::find(original.takeOrder, takeId);
    if (take == original.takeOrder.end()) return failure(groupId, "missing_linked_take", "함께 적용할 녹음 패스를 선택해주세요.");

    const auto pass = static_cast<std::size_t>(take - original.takeOrder.begin());
    struct Pass {
        Id group, take;
        TakeRange available;
    };
    std::vector<Pass> passes;
    TakeRange overlap { {}, { std::numeric_limits<std::int64_t>::max() } };
    for (const auto& id : ids) {
        const auto& related = project.takeGroups.at(id);
        if (pass >= related.takeOrder.size())
            return failure(id, "missing_linked_take", "같은 녹음 패스가 없는 트랙이 있습니다.");

        const auto& peer = related.takeOrder[pass];
        const auto span = takeRange(project, related, peer);
        if (!span) return failure(id, "invalid_take_range", "함께 선택할 테이크 범위를 계산할 수 없습니다.");

        passes.push_back({ id, peer, *span });
        overlap.begin = std::max(overlap.begin, span->begin);
        overlap.end = std::min(overlap.end, span->end);
    }
    const auto selected = whole ? overlap : TakeRange { range->section.begin, range->section.end };
    if (selected.begin < overlap.begin || selected.end > overlap.end || selected.end <= selected.begin || (range && range->section.wholeTake))
        return failure(groupId, "invalid_linked_take_range", "모든 연결 트랙에 녹음된 공통 범위를 선택해주세요.");

    Apply result;
    for (const auto& peer : passes) {
        const bool entire = whole && peer.available.begin == selected.begin && peer.available.end == selected.end;
        const TakeSection section { peer.take, selected.begin, selected.end, entire };
        if (whole) {
            auto group = project.takeGroups.at(peer.group);
            if (!validTakeSection(project, group, section))
                return failure(peer.group, "invalid_linked_take_range", "공통 범위에 해당 트랙의 녹음 샘플이 없습니다.");

            group.sections = { section };
            result.commands.emplace_back(Put<TakeGroup> { peer.group, std::move(group), PutMode::replace });
            continue;
        }
        auto planned = planTakeEdit(project, ReplaceCompRange { peer.group, section });
        if (const auto* issues = std::get_if<ValidationIssues>(&planned)) return *issues;

        auto& commands = std::get<Apply>(planned).commands;
        result.commands.insert(result.commands.end(), std::make_move_iterator(commands.begin()), std::make_move_iterator(commands.end()));
    }
    return result;
}

CompClips compileCompClips(const Project& project)
{
    CompClips result;
    for (const auto& [groupId, group] : project.takeGroups) {
        for (std::size_t index = 0; index < group.sections.size(); ++index) {
            auto section = group.sections[index];
            const auto range = takeRange(project, group, section.takeId);
            if (!range) continue;

            const auto id = groupId + "/comp/" + std::to_string(index);
            const auto span = section.wholeTake ? *range : TakeRange { section.begin, section.end };
            if (const auto audio = group.audioTakes.find(section.takeId); audio != group.audioTakes.end()) {
                if (auto clip = sliceClip(project, audio->second, span)) result.audio.emplace(id, std::move(*clip));
            } else if (auto clip = sliceClip(project, group.midiTakes.at(section.takeId), span)) {
                result.midi.emplace(id, std::move(*clip));
            }
        }
    }
    return result;
}

CompClips arrangementClips(const Project& project)
{
    auto arrangement = compileCompClips(project);
    arrangement.audio.insert(project.audioClips.begin(), project.audioClips.end());
    arrangement.midi.insert(project.midiClips.begin(), project.midiClips.end());

    std::map<Id, MidiClip> windows;
    for (auto& [id, clip] : arrangement.midi) {
        if (!clip.loop) {
            windows.emplace(id, std::move(clip));
            continue;
        }

        visitClipWindows(clip.length, clip.loop, [&](const ClipWindow<Ticks>& window) {
            windows.emplace(id + "/loop/" + std::to_string(window.playback.value), MidiClip { clip.trackId,
                clip.patternId, { clip.position.value + window.playback.value }, { clip.sourceOffset.value + window.source.value },
                window.length });
        });
    }
    arrangement.midi = std::move(windows);
    return arrangement;
}

CompClips playbackClips(const Project& project)
{
    auto result = arrangementClips(project);
    const auto frozen = [&](const auto& entry) { return project.tracks.at(entry.second.trackId).frozen.has_value(); };
    std::erase_if(result.audio, frozen);
    std::erase_if(result.midi, frozen);

    for (const auto& [id, track] : project.tracks) {
        if (!track.frozen) continue;

        AudioClip audio;
        audio.trackId = id;
        audio.assetHash = track.frozen->assetHash;
        audio.position = track.frozen->position;
        audio.sourceLength = project.assets.at(audio.assetHash).length;
        result.audio.emplace(id + "/frozen", std::move(audio));
    }
    return result;
}

}
