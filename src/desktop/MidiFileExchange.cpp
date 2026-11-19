#include "MidiFileExchange.h"

#include "project/MidiEdit.h"
#include "project/TakeEdit.h"
#include "project/TimeGrid.h"
#include "storage/FileIO.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <deque>
#include <iterator>
#include <limits>

namespace ayotbi::desktop {
namespace {

namespace model = ayotbi::project;
constexpr auto maxFileBytes = 32 * 1024 * 1024;
constexpr auto maxEvents = 200000;
constexpr auto maxMidiDelta = 0x0fffffff;

struct Channel {
    std::array<std::deque<std::pair<model::Ticks, int>>, 128> notes;
    model::Pattern pattern;
};

model::Id newId() { return juce::Uuid().toString().toStdString(); }

storage::StoreError error(const char* code, const char* message)
{
    return { code, message, {} };
}

std::optional<model::Ticks> scaledTick(double timestamp, int sourcePpq, int targetPpq)
{
    const auto converted = std::round(static_cast<long double>(timestamp) * targetPpq / sourcePpq);
    if (!std::isfinite(converted) || converted < 0 || converted >= static_cast<long double>(std::numeric_limits<std::int64_t>::max()))
        return {};
    return model::Ticks { static_cast<std::int64_t>(converted) };
}

void appendChannel(MidiFileImport& result, std::vector<model::Id>& trackOrder,
    model::Pattern pattern, juce::String name, model::Ticks start)
{
    const auto trackId = newId();
    const auto patternId = newId();
    const auto length = pattern.length;
    model::Track track;
    track.name = name.toStdString();
    track.kind = model::TrackKind::midi;
    model::Route route;
    route.sourceTrackId = trackId;

    trackOrder.push_back(trackId);
    result.edit.commands.push_back(model::Put<model::Track> { trackId, std::move(track) });
    result.edit.commands.push_back(model::Put<model::Route> { newId(), route });
    result.edit.commands.push_back(model::Put<model::Pattern> { patternId, std::move(pattern) });
    result.edit.commands.push_back(model::Put<model::MidiClip> { newId(), { trackId, patternId, start, {}, length } });
    ++result.trackCount;
}

void add(std::vector<juce::MidiMessage>& sequence, juce::MidiMessage message, std::int64_t tick)
{
    message.setTimeStamp(static_cast<double>(tick));
    sequence.push_back(std::move(message));
}

class ImportedTimeMap {
public:
    void read(const juce::MidiMessage& message, int type, int sourcePpq, int destinationPpq)
    {
        const auto position = scaledTick(message.getTimeStamp(), sourcePpq, destinationPpq);
        if (!position || message.getMetaEventLength() != (type == 0x51 ? 3 : 4)) {
            issue_ = error("midi_time_map_event", "MIDI 템포·박자표 이벤트를 읽을 수 없습니다.");
            return;
        }

        const auto* data = message.getMetaEventData();
        if (type == 0x51) {
            const int microseconds = (data[0] << 16) | (data[1] << 8) | data[2];
            constexpr auto fastest = static_cast<int>(60000000.0 / model::maxEditableBpm);
            constexpr auto slowest = static_cast<int>(60000000.0 / model::minEditableBpm);
            if (microseconds < fastest || microseconds > slowest) {
                issue_ = error("midi_time_map_tempo", "파일의 BPM이 20~300 범위를 벗어났습니다.");
                return;
            }

            const auto [at, inserted] = tempos_.emplace(*position, microseconds);
            if (!inserted && at->second != microseconds)
                issue_ = error("midi_time_map_conflict", "같은 위치에 서로 다른 MIDI 템포가 있습니다.");
            return;
        }

        const int numerator = data[0];
        const int denominator = data[1] < std::numeric_limits<int>::digits ? 1 << data[1] : 0;
        if (!model::supportedMeter(numerator, denominator)) {
            issue_ = error("midi_time_map_meter", "파일에 지원하지 않는 MIDI 박자표가 있습니다.");
            return;
        }

        const std::pair meter { numerator, denominator };
        const auto [at, inserted] = meters_.emplace(*position, meter);
        if (!inserted && at->second != meter)
            issue_ = error("midi_time_map_conflict", "같은 위치에 서로 다른 MIDI 박자표가 있습니다.");
    }

    void finish(const model::Project& source, MidiFileImport& imported)
    {
        if (issue_) {
            imported.timeMap = std::move(*issue_);
            return;
        }
        if (tempos_.empty() && meters_.empty()) return;

        const model::Project smfDefaults;
        tempos_.try_emplace(model::Ticks {}, static_cast<int>(60000000.0 / smfDefaults.tempoMap.front().bpm));
        meters_.try_emplace(model::Ticks {}, smfDefaults.timeSignatures.front().numerator,
            smfDefaults.timeSignatures.front().denominator);

        auto candidate = source;
        candidate.tempoMap.clear();
        candidate.timeSignatures.clear();
        const auto& firstTempo = source.tempoMap.empty() ? smfDefaults.tempoMap.front() : source.tempoMap.front();
        const auto& firstMeter = source.timeSignatures.empty() ? smfDefaults.timeSignatures.front() : source.timeSignatures.front();
        for (const auto& [position, microseconds] : tempos_)
            candidate.tempoMap.push_back({ position.value == 0 ? firstTempo.id : newId(),
                position, 60000000.0 / microseconds });
        for (const auto& [position, meter] : meters_)
            candidate.timeSignatures.push_back({ position.value == 0 ? firstMeter.id : newId(), position, meter.first, meter.second });

        if (auto failure = model::validatePlaybackTimeMap(candidate)) {
            imported.timeMap = storage::StoreError { failure->code, failure->message, { *failure } };
            return;
        }

        imported.timeMap = model::SetTimeMap { std::move(candidate.tempoMap), std::move(candidate.timeSignatures) };
    }

private:
    std::map<model::Ticks, int> tempos_;
    std::map<model::Ticks, std::pair<int, int>> meters_;
    std::optional<storage::StoreError> issue_;
};

juce::MidiMessageSequence sortedTrack(std::vector<juce::MidiMessage> messages)
{
    const auto priority = [](const auto& event) {
        if (event.isMetaEvent()) return 0;
        if (event.isNoteOff()) return 1;
        return event.isNoteOn() ? 3 : 2;
    };
    std::stable_sort(messages.begin(), messages.end(), [&](const auto& a, const auto& b) {
        return std::pair { a.getTimeStamp(), priority(a) } < std::pair { b.getTimeStamp(), priority(b) };
    });

    juce::MidiMessageSequence track;
    for (auto& event : messages) track.addEvent(std::move(event));
    return track;
}

}

storage::StoreResult<project::Apply> MidiFileImport::takeEdit(bool replaceTimeMap) &&
{
    if (!replaceTimeMap) return std::move(edit);
    if (const auto* failure = std::get_if<storage::StoreError>(&timeMap)) return *failure;

    auto* map = std::get_if<project::SetTimeMap>(&timeMap);
    if (!map) return error("midi_time_map_missing", "파일에 가져올 템포·박자표가 없습니다.");

    for (auto& command : edit.commands)
        if (auto* clip = std::get_if<project::Put<project::MidiClip>>(&command)) clip->value.position = {};
    edit.commands.push_back(std::move(*map));
    return std::move(edit);
}

storage::StoreResult<MidiFileImport> readMidiFile(const juce::File& path, const project::Project& project, project::Ticks start)
{
    if (start.value < 0 || project.ticksPerQuarter <= 0)
        return error("midi_file_time", "프로젝트의 MIDI 삽입 위치를 확인해주세요.");

    const auto size = path.getSize();
    if (size < 14 || size > maxFileBytes)
        return error("midi_file_size", "14바이트 이상, 32 MiB 이하의 MIDI 파일을 선택해주세요.");

    auto input = path.createInputStream();
    char header[4];
    if (!input || input->read(header, 4) != 4 || std::memcmp(header, "MThd", 4) != 0 || !input->setPosition(0))
        return error("midi_file_header", "표준 MIDI 파일의 헤더를 읽을 수 없습니다.");

    juce::MidiFile file;
    int format = -1;
    if (!file.readFrom(*input, false, &format) || (format != 0 && format != 1) || file.getTimeFormat() <= 0
        || file.getNumTracks() == 0 || (format == 0 && file.getNumTracks() != 1))
        return error("midi_file_format", "PPQ 시간 형식의 Type 0 또는 Type 1 MIDI 파일을 선택해주세요.");

    MidiFileImport result;
    ImportedTimeMap parsedTimeMap;
    auto order = project.trackOrder;
    auto remaining = maxEvents;
    for (int index = 0; index < file.getNumTracks(); ++index) {
        const auto& source = *file.getTrack(index);
        if (source.getNumEvents() > remaining) return error("midi_file_events", "MIDI 파일의 이벤트 200,000개 제한을 넘었습니다.");
        remaining -= source.getNumEvents();

        auto name = path.getFileNameWithoutExtension() + " " + juce::String(index + 1);
        std::map<int, Channel> channels;
        for (int i = 0; i < source.getNumEvents(); ++i) {
            const auto& message = source.getEventPointer(i)->message;
            if (message.isTrackNameEvent()) {
                const auto title = message.getTextFromTextMetaEvent().trim();
                if (title.isNotEmpty()) name = title.substring(0, 160);
                continue;
            }
            if (message.isEndOfTrackMetaEvent()) continue;
            const auto type = message.getMetaEventType();
            if (type == 0x51 || type == 0x58) {
                parsedTimeMap.read(message, type, file.getTimeFormat(), project.ticksPerQuarter);
                ++result.timeEvents;
                ++result.skipped;
                continue;
            }

            if (!message.isNoteOnOrOff() && !message.isController() && !message.isPitchWheel()) {
                ++result.skipped;
                continue;
            }

            const auto tick = scaledTick(message.getTimeStamp(), file.getTimeFormat(), project.ticksPerQuarter);
            if (!tick || tick->value >= std::numeric_limits<std::int64_t>::max() - 1 - start.value)
                return error("midi_file_time", "MIDI 이벤트 위치가 프로젝트 시간 범위를 벗어났습니다.");

            auto& channel = channels[message.getChannel()];
            auto& pattern = channel.pattern;
            if (message.isNoteOn()) {
                channel.notes[static_cast<std::size_t>(message.getNoteNumber())].emplace_back(*tick, message.getVelocity());
            } else if (message.isNoteOff()) {
                const auto pitch = message.getNoteNumber();
                auto& notes = channel.notes[static_cast<std::size_t>(pitch)];
                if (notes.empty()) { ++result.skipped; continue; }

                const auto [begin, velocity] = notes.front();
                notes.pop_front();
                const auto end = std::max(tick->value, begin.value + 1);
                pattern.notes.emplace(newId(), model::Note { begin, { end - begin.value }, pitch, velocity });
                pattern.length.value = std::max(pattern.length.value, end);
            } else {
                const bool bend = message.isPitchWheel();
                pattern.controls.emplace(newId(), model::MidiControl { *tick,
                    bend ? -1 : message.getControllerNumber(), bend ? message.getPitchWheelValue() : message.getControllerValue(), i });
                pattern.length.value = std::max(pattern.length.value, tick->value + 1);
            }
        }

        for (auto& [channel, content] : channels) {
            for (const auto& notes : content.notes) result.skipped += notes.size();
            if (content.pattern.length.value == 0) continue;

            auto trackName = name;
            if (channels.size() > 1 || channel != 1) trackName += " · CH " + juce::String(channel);
            appendChannel(result, order, std::move(content.pattern), trackName, start);
        }
    }

    if (result.trackCount == 0) return error("midi_file_empty", "가져올 노트 또는 표현 이벤트가 없습니다.");

    result.edit.commands.push_back(model::SetTrackOrder { std::move(order) });
    parsedTimeMap.finish(project, result);
    return result;
}

storage::StoreResult<std::size_t> writeMidiFile(const juce::File& path, const project::Project& project, int format)
{
    if ((format != 0 && format != 1) || project.ticksPerQuarter <= 0 || project.ticksPerQuarter > 32767)
        return error("midi_file_format", "Type 0·1과 PPQ 1~32767 범위만 내보낼 수 있습니다.");

    std::map<model::Id, std::vector<const model::MidiClip*>> clips;
    const auto arrangement = model::arrangementClips(project);
    for (const auto& entry : arrangement.midi) clips[entry.second.trackId].push_back(&entry.second);
    if (clips.empty()) return error("midi_file_empty", "내보낼 MIDI 클립이 없습니다.");
    if (format == 0 && clips.size() > 16)
        return error("midi_file_channels", "Type 0은 최대 16개 MIDI 트랙을 채널로 구분합니다. Type 1을 선택해주세요.");
    if (clips.size() >= 65535)
        return error("midi_file_tracks", "표준 MIDI 파일의 트랙 수 제한을 넘었습니다.");

    juce::MidiFile file;
    file.setTicksPerQuarterNote(project.ticksPerQuarter);
    std::vector<juce::MidiMessage> conductor;
    for (const auto& point : project.tempoMap) {
        const auto tempo = std::round(60000000.0 / point.bpm);
        if (!std::isfinite(tempo) || tempo < 1 || tempo > 0xffffff || point.position.value > maxMidiDelta)
            return error("midi_file_tempo", "템포가 표준 MIDI 파일의 표현 범위를 벗어났습니다.");

        add(conductor, juce::MidiMessage::tempoMetaEvent(static_cast<int>(tempo)), point.position.value);
    }
    for (const auto& meter : project.timeSignatures) {
        if (meter.numerator > 255 || meter.position.value > maxMidiDelta)
            return error("midi_file_meter", "박자가 표준 MIDI 파일의 표현 범위를 벗어났습니다.");

        add(conductor, juce::MidiMessage::timeSignatureMetaEvent(meter.numerator, meter.denominator), meter.position.value);
    }
    if (format == 1) file.addTrack(sortedTrack(std::move(conductor)));

    int channel = 1;
    std::size_t exported = 0;
    for (const auto& id : project.trackOrder) {
        if (!clips.contains(id)) continue;

        std::vector<juce::MidiMessage> sequence;
        if (format == 1) add(sequence, juce::MidiMessage::textMetaEvent(3, juce::String(project.tracks.at(id).name)), 0);
        std::array<std::vector<std::pair<std::int64_t, std::int64_t>>, 128> ranges;
        for (const auto* clip : clips.at(id)) {
            if (clip->position.value + clip->length.value > maxMidiDelta)
                return error("midi_file_time", "MIDI 클립이 내보낼 수 있는 시간 범위를 벗어났습니다.");

            const auto& pattern = project.patterns.at(clip->patternId);
            for (const auto& [noteId, note] : pattern.notes) {
                (void)noteId;
                const auto left = std::max(note.position.value, clip->sourceOffset.value);
                const auto right = std::min(note.position.value + note.length.value, clip->sourceOffset.value + clip->length.value);
                if (left >= right) continue;

                const auto begin = clip->position.value + (left - clip->sourceOffset.value);
                const auto end = clip->position.value + (right - clip->sourceOffset.value);
                ranges[static_cast<std::size_t>(note.pitch)].emplace_back(begin, end);
                if (exported + 2 > maxEvents) return error("midi_file_events", "내보내기 이벤트 200,000개 제한을 넘었습니다.");
                exported += 2;
                add(sequence, juce::MidiMessage::noteOn(channel, note.pitch, static_cast<juce::uint8>(note.velocity)), begin);
                add(sequence, juce::MidiMessage::noteOff(channel, note.pitch), end);
            }
            for (const auto& event : model::sliceMidiControls(pattern, clip->sourceOffset, clip->length)) {
                if (exported == maxEvents) return error("midi_file_events", "내보내기 이벤트 200,000개 제한을 넘었습니다.");
                ++exported;
                add(sequence, event.controller == -1 ? juce::MidiMessage::pitchWheel(channel, event.value)
                    : juce::MidiMessage::controllerEvent(channel, event.controller, event.value), clip->position.value + event.position.value);
            }
        }

        for (auto& notes : ranges) {
            std::sort(notes.begin(), notes.end());
            for (std::size_t i = 1; i < notes.size(); ++i)
                if (notes[i].first < notes[i - 1].second)
                    return error("midi_file_overlapping_notes", "한 트랙에서 같은 음높이의 노트가 겹칩니다. 겹치는 노트를 정리해주세요.");
        }

        if (format == 0) {
            conductor.insert(conductor.end(), std::make_move_iterator(sequence.begin()), std::make_move_iterator(sequence.end()));
            ++channel;
        } else {
            file.addTrack(sortedTrack(std::move(sequence)));
        }
    }
    if (format == 0) file.addTrack(sortedTrack(std::move(conductor)));
    if (exported == 0) return error("midi_file_empty", "내보낼 노트 또는 표현 이벤트가 없습니다.");

    juce::MemoryOutputStream output;
    if (!file.writeTo(output, format) || output.getDataSize() > maxFileBytes)
        return error("midi_file_write", "MIDI 파일을 인코딩하지 못했습니다.");

    try {
        const std::filesystem::path destination(path.getFullPathName().toStdString());
        storage::detail::atomicWrite(destination.parent_path(), destination,
            { static_cast<const char*>(output.getData()), output.getDataSize() });
        return exported;
    } catch (const std::exception& failure) {
        return storage::StoreError { "midi_file_write", failure.what(), {} };
    }
}

}
