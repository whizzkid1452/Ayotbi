#include "SongForm.h"
#include "AudioClipEdit.h"
#include "TimeGrid.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace ayotbi::project {
namespace {

constexpr Ticks timelineEnd { std::numeric_limits<std::int64_t>::max() };

enum class Contents { original, copy, empty, prefix };

struct Span {
    TakeRange source;
    Ticks output;
    Contents contents;

    [[nodiscard]] bool hasMaterial() const { return contents == Contents::original || contents == Contents::copy; }
};

ValidationIssues failure(const char* code, const char* message)
{
    return { { "arrangement", code, message } };
}

Ticks translate(const Span& span, Ticks tick)
{
    const auto offset = tick.value - span.source.begin.value;
    if (offset > timelineEnd.value - span.output.value) throw std::overflow_error("Arrangement exceeds the tick range");

    return { span.output.value + offset };
}

std::vector<Span> layout(const SongFormEdit& edit)
{
    const auto [begin, end] = edit.range;
    auto destination = Ticks {};
    std::vector<Span> spans;
    const auto append = [&](Ticks from, Ticks to, Contents contents = Contents::original) {
        if (from == to) return;

        const Span span { { from, to }, destination, contents };
        spans.push_back(span);
        if (to != timelineEnd) destination = translate(span, to);
    };
    switch (edit.action) {
    case SongFormAction::insert:
        append({}, begin);
        append(begin, end, Contents::empty);
        append(begin, timelineEnd);
        break;
    case SongFormAction::remove:
        append({}, begin);
        append(end, timelineEnd);
        break;
    case SongFormAction::duplicate:
        append({}, end);
        append(begin, end, Contents::copy);
        append(end, timelineEnd);
        break;
    case SongFormAction::move:
        if (edit.destination < begin) {
            append({}, edit.destination);
            append(begin, end);
            append(edit.destination, begin);
            append(end, timelineEnd);
        } else {
            append({}, begin);
            append(end, edit.destination);
            append(begin, end);
            append(edit.destination, timelineEnd);
        }
        break;
    }
    return spans;
}

bool includes(const Span& span, Ticks position)
{
    return position >= span.source.begin && position < span.source.end;
}

template <class Point, class SameValue>
std::vector<Point> spliceTimeMap(const std::vector<Point>& source, const std::vector<Span>& spans,
    const std::function<Id()>& newId, SameValue sameValue)
{
    std::vector<Point> points;
    for (const auto& span : spans) {
        auto next = std::ranges::upper_bound(source, span.source.begin, {}, &Point::position);
        auto active = *std::prev(next);
        const bool hasBoundary = active.position == span.source.begin;
        const bool keepId = hasBoundary && span.contents == Contents::original;
        if (hasBoundary || points.empty() || !sameValue(points.back(), active)) {
            if (!keepId) active.id = newId();

            active.position = span.output;
            points.push_back(std::move(active));
        }
        while (span.contents != Contents::prefix && next != source.end() && next->position < span.source.end) {
            auto point = *next++;
            if (span.contents != Contents::original) point.id = newId();

            point.position = translate(span, point.position);
            points.push_back(std::move(point));
        }
    }
    return points;
}

struct CopiedPatterns {
    std::map<Id, Pattern>& patterns;
    const std::function<Id()>& newId;
    std::map<Id, Id> copies;

    template <class Clip>
    void relink(Clip& clip, const Span& span)
    {
        if constexpr (std::is_same_v<Clip, MidiClip>) {
            if (span.contents != Contents::copy) return;

            const auto [found, fresh] = copies.try_emplace(clip.patternId);
            if (fresh) {
                found->second = newId();
                const auto& input = patterns.at(clip.patternId);
                Pattern cloned { input.length, {}, {} };
                for (const auto& entry : input.notes) cloned.notes.emplace(newId(), entry.second);
                for (const auto& entry : input.controls) cloned.controls.emplace(newId(), entry.second);

                patterns.emplace(found->second, std::move(cloned));
            }
            clip.patternId = found->second;
        }
    }
};

template <class Clip>
std::map<Id, Clip> spliceClips(const Project& project, const std::map<Id, Clip>& clips,
    const std::vector<Span>& spans, CopiedPatterns& patterns, const std::function<Id()>& newId)
{
    std::map<Id, Clip> shifted;
    for (const auto& [id, clip] : clips) {
        bool originalUsed = false;
        for (const auto& span : spans) {
            if (!span.hasMaterial()) continue;

            auto part = sliceClip(project, clip, span.source);
            if (!part) continue;

            part->position = translate(span, part->position);
            patterns.relink(*part, span);
            const bool preserve = !originalUsed && span.contents == Contents::original;
            shifted.emplace(preserve ? id : newId(), std::move(*part));
            originalUsed = originalUsed || preserve;
        }
    }
    return shifted;
}

std::map<Id, TimelineMarker> spliceMarkers(const std::map<Id, TimelineMarker>& markers,
    const std::vector<Span>& spans, const std::function<Id()>& newId)
{
    std::map<Id, TimelineMarker> shifted;
    for (const auto& span : spans) {
        if (!span.hasMaterial()) continue;

        for (const auto& [id, marker] : markers) {
            if (!includes(span, marker.position)) continue;

            shifted.emplace(span.contents == Contents::copy ? newId() : id,
                TimelineMarker { marker.name, translate(span, marker.position) });
        }
    }
    return shifted;
}

using Curve = std::vector<std::pair<Id, AutomationPoint>>;

double valueAt(const Curve& curve, Ticks time)
{
    const auto next = std::ranges::lower_bound(curve, time, {}, [](const auto& point) { return point.second.position; });
    if (next == curve.begin()) return next->second.value;
    if (next == curve.end()) return curve.back().second.value;

    const auto& from = std::prev(next)->second;
    const auto& to = next->second;
    const auto ratio = static_cast<double>(time.value - from.position.value) / static_cast<double>(to.position.value - from.position.value);
    return std::lerp(from.value, to.value, ratio);
}

void spliceCurve(AutomationLane& lane, const std::vector<Span>& spans, const std::function<Id()>& newId)
{
    if (lane.points.empty()) return;

    Curve source(lane.points.begin(), lane.points.end());
    std::ranges::sort(source, {}, [](const auto& point) { return point.second.position; });
    lane.points.clear();
    for (const auto& span : spans) {
        const auto start = std::ranges::lower_bound(source, span.source.begin, {}, [](const auto& point) { return point.second.position; });
        const auto stop = std::ranges::lower_bound(start, source.end(), span.source.end, {},
            [](const auto& point) { return point.second.position; });
        const auto leftValue = valueAt(source, span.source.begin);
        if (!span.hasMaterial() || start == stop || start->second.position != span.source.begin)
            lane.points.emplace(newId(), AutomationPoint { span.output, leftValue });
        if (span.hasMaterial()) {
            for (auto point = start; point != stop; ++point)
                lane.points.emplace(span.contents == Contents::copy ? newId() : point->first,
                    AutomationPoint { translate(span, point->second.position), point->second.value });
        }

        const Ticks last { span.source.end.value - 1 };
        const bool finishesOnPoint = start != stop && std::prev(stop)->second.position == last;
        if (span.source.end != timelineEnd && last > span.source.begin
            && (!finishesOnPoint || !span.hasMaterial()))
            lane.points.emplace(newId(), AutomationPoint {
                translate(span, last), span.hasMaterial() ? valueAt(source, last) : leftValue
            });
    }
}

template <class Clip>
void sliceTakes(const Project& project, const std::map<Id, Clip>& from, std::map<Id, Clip>& to, const Span& span,
    std::map<Id, Id>& ids, std::set<Id>& used, CopiedPatterns& patterns, const std::function<Id()>& newId)
{
    for (const auto& [id, clip] : from) {
        auto part = sliceClip(project, clip, span.source);
        if (!part) continue;

        const bool original = span.contents == Contents::original && used.insert(id).second;
        const auto target = original ? id : newId();
        ids.emplace(id, target);
        part->position = translate(span, part->position);
        patterns.relink(*part, span);
        to.emplace(target, std::move(*part));
    }
}

ClipEditPlan spliceTakes(const Project& project, Project& candidate, const std::vector<Span>& spans, CopiedPatterns& patterns, const std::function<Id()>& newId)
{
    candidate.takeGroups.clear();
    std::map<std::pair<Id, Ticks>, Id> captureGroups;
    std::set<Id> retainedCaptureIds;
    for (const auto& [id, group] : project.takeGroups) {
        bool originalUsed = false;
        std::set<Id> used;
        for (const auto& span : spans) {
            if (!span.hasMaterial()) continue;

            TakeGroup part;
            part.trackId = group.trackId;
            std::map<Id, Id> ids;
            sliceTakes(project, group.audioTakes, part.audioTakes, span, ids, used, patterns, newId);
            sliceTakes(project, group.midiTakes, part.midiTakes, span, ids, used, patterns, newId);
            if (ids.empty()) continue;
            if (ids.size() == 1)
                return failure("take_span_requires_two", "구간 경계에 테이크가 하나만 남습니다. 테이크 밖의 마디 경계를 선택해주세요.");

            if (group.captureGroup) {
                const auto key = std::pair { *group.captureGroup, span.output };
                const auto [capture, added] = captureGroups.try_emplace(key);
                if (added) {
                    const auto preserve = span.contents == Contents::original && retainedCaptureIds.insert(*group.captureGroup).second;
                    capture->second = preserve ? *group.captureGroup : newId();
                }
                part.captureGroup = capture->second;
                for (const auto& take : group.takeOrder)
                    if (const auto found = ids.find(take); found != ids.end()) part.takeOrder.push_back(found->second);
            }
            for (auto section : group.sections) {
                const auto take = ids.find(section.takeId);
                if (take == ids.end()) continue;
                if (section.wholeTake) {
                    const auto range = *takeRange(project, group, section.takeId);
                    section.begin = range.begin;
                    section.end = range.end;
                }

                const auto begin = std::max(section.begin, span.source.begin);
                const auto end = std::min(section.end, span.source.end);
                if (end > begin)
                    part.sections.push_back({ take->second, translate(span, begin), translate(span, end), section.wholeTake });
            }
            const bool preserve = !originalUsed && span.contents == Contents::original;
            candidate.takeGroups.emplace(preserve ? id : newId(), std::move(part));
            originalUsed = originalUsed || preserve;
        }
    }
    return Apply {};
}

template <class Object>
void appendChanges(Apply& edit, const std::map<Id, Object>& before, std::map<Id, Object>& after)
{
    for (const auto& [id, value] : before) {
        (void)value;
        if (!after.contains(id)) edit.commands.emplace_back(Erase<Object> { id });
    }
    for (auto& [id, updated] : after) {
        const auto existing = before.find(id);
        if (existing == before.end()) edit.commands.emplace_back(Put<Object> { id, std::move(updated) });
        else if (existing->second != updated) edit.commands.emplace_back(Put<Object> { id, std::move(updated), PutMode::replace });
    }
}

ClipEditPlan planLayout(const Project& project, const std::vector<Span>& spans, Ticks barOne,
    const std::function<Id()>& generateId)
{
    try {
        std::set<Id> generated;
        const std::function<Id()> newId = [&] {
            auto id = generateId();
            if (!isObjectId(id) || !generated.insert(id).second) throw std::invalid_argument("Invalid generated ID");

            return id;
        };

        auto candidate = project;
        candidate.barOne = barOne;
        if (barOne.value != 0) candidate.schemaVersion = std::max(candidate.schemaVersion, barOriginProjectSchema);
        CopiedPatterns patterns { candidate.patterns, newId, {} };
        candidate.tempoMap = spliceTimeMap(project.tempoMap, spans, newId, [](const TempoPoint& a, const TempoPoint& b) {
            return a.bpm == b.bpm;
        });
        candidate.timeSignatures = spliceTimeMap(project.timeSignatures, spans, newId, [](const TimeSignature& a, const TimeSignature& b) {
            return a.numerator == b.numerator && a.denominator == b.denominator;
        });
        if (const auto issue = validatePlaybackTimeMap(candidate)) return ValidationIssues { *issue };

        candidate.audioClips = spliceClips(project, project.audioClips, spans, patterns, newId);
        candidate.midiClips = spliceClips(project, project.midiClips, spans, patterns, newId);
        candidate.markers = spliceMarkers(project.markers, spans, newId);
        if (spans.front().contents == Contents::prefix) {
            for (auto& [id, track] : candidate.tracks) {
                (void)id;
                if (track.frozen) track.frozen->position = translate(spans.back(), track.frozen->position);
            }
        }
        for (auto& [id, lane] : candidate.automation) {
            (void)id;
            spliceCurve(lane, spans, newId);
        }
        if (auto takes = spliceTakes(project, candidate, spans, patterns, newId); std::holds_alternative<ValidationIssues>(takes)) return takes;
        if (auto issues = validateProject(candidate); !issues.empty()) return issues;

        Apply result;
        if (candidate.tempoMap != project.tempoMap || candidate.timeSignatures != project.timeSignatures || barOne != project.barOne)
            result.commands.emplace_back(SetTimeMap { std::move(candidate.tempoMap), std::move(candidate.timeSignatures), barOne });
        appendChanges(result, project.tracks, candidate.tracks);
        appendChanges(result, project.audioClips, candidate.audioClips);
        appendChanges(result, project.patterns, candidate.patterns);
        appendChanges(result, project.midiClips, candidate.midiClips);
        appendChanges(result, project.markers, candidate.markers);
        appendChanges(result, project.automation, candidate.automation);
        appendChanges(result, project.takeGroups, candidate.takeGroups);
        return result;
    } catch (const std::overflow_error&) {
        return failure("song_range_overflow", "편집한 구간이 프로젝트 위치 범위를 벗어납니다.");
    } catch (const std::invalid_argument&) {
        return failure("song_id_collision", "구간 복제나 분할에 필요한 새 ID를 만들지 못했습니다.");
    }
}

}

ClipEditPlan planSongFormEdit(const Project& project, const SongFormEdit& edit, const std::function<Id()>& newId)
{
    const auto atBar = [&](Ticks tick) {
        const auto bar = barAt(project, tick);
        return bar && bar->start == tick && secondsAtTicks(project, tick) <= 86400;
    };
    if (edit.range.begin >= edit.range.end || !atBar(edit.range.begin) || !atBar(edit.range.end))
        return failure("invalid_song_range", "시작과 끝을 마디 경계에 맞춰 구간을 선택해주세요.");
    if (edit.action == SongFormAction::move
        && (!atBar(edit.destination) || (edit.destination >= edit.range.begin && edit.destination <= edit.range.end)))
        return failure("invalid_song_destination", "선택 구간 바깥의 마디 시작으로 옮겨주세요.");

    try {
        const auto spans = layout(edit);
        auto barOne = project.barOne;
        if (barOne.value != 0) {
            const auto span = std::ranges::find_if(spans, [barOne](const Span& item) {
                return item.contents == Contents::original && includes(item, barOne);
            });
            barOne = span != spans.end() ? translate(*span, barOne) : edit.range.begin;
        }
        return planLayout(project, spans, barOne, newId);
    } catch (const std::overflow_error&) {
        return failure("song_range_overflow", "편집한 구간이 프로젝트 위치 범위를 벗어납니다.");
    }
}

ClipEditPlan planPrependBars(const Project& project, int bars, const std::function<Id()>& newId)
{
    const auto first = barAt(project, {});
    if (bars <= 0 || !first || first->length.value > (timelineEnd.value - project.barOne.value) / bars)
        return failure("invalid_song_range", "곡 앞에 추가할 마디 수가 곡의 시간 범위를 벗어납니다.");

    const Ticks duration { first->length.value * bars };
    const std::vector<Span> spans {
        { { {}, duration }, {}, Contents::prefix },
        { { {}, timelineEnd }, duration, Contents::original }
    };
    return planLayout(project, spans, { project.barOne.value + duration.value }, newId);
}

}
