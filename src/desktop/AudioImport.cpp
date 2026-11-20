#include "AudioImport.h"
#include "engine/AudioRecording.h"
#include "project/AudioClipEdit.h"
#include "storage/JuceFilePath.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <array>

namespace ayotbi::desktop {

storage::StoreResult<ImportedAudio> importAudio(const juce::File& source,
    const juce::File& scratchFolder, storage::ProjectStore& store,
    const std::function<bool()>& cancelled)
{
    const auto failure = [](const char* code, const juce::String& message) -> storage::StoreResult<ImportedAudio> {
        return storage::StoreError { code, message.toStdString(), {} };
    };
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(source));
    if (!reader) return failure("audio_format", juce::String::fromUTF8("지원하는 오디오 파일을 읽을 수 없습니다."));
    if (!std::isfinite(reader->sampleRate) || reader->sampleRate < 8000 || reader->sampleRate > 384000
        || reader->sampleRate != std::floor(reader->sampleRate)
        || reader->numChannels < 1 || reader->numChannels > 2 || reader->lengthInSamples <= 0
        || static_cast<double>(reader->lengthInSamples) / reader->sampleRate > 86400)
        return failure("audio_range", juce::String::fromUTF8("8~384kHz 모노·스테레오, 최대 24시간 오디오를 지원합니다."));

    if (const auto result = scratchFolder.createDirectory(); result.failed())
        return failure("audio_io", result.getErrorMessage());
    juce::TemporaryFile temporary(scratchFolder.getChildFile(juce::Uuid().toString() + ".wav"));
    auto output = temporary.getFile().createOutputStream();
    if (!output) return failure("audio_io", juce::String::fromUTF8("임시 WAV 파일을 만들 수 없습니다."));
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(output.release(), reader->sampleRate,
        reader->numChannels, 24, {}, 0));
    if (!writer) return failure("audio_io", juce::String::fromUTF8("WAV 변환을 시작할 수 없습니다."));

    constexpr int blockSize = 8192;
    juce::AudioBuffer<float> buffer(static_cast<int>(reader->numChannels), blockSize);
    for (juce::int64 position = 0; position < reader->lengthInSamples; position += blockSize) {
        if (cancelled && cancelled()) return failure("cancelled", juce::String::fromUTF8("가져오기를 취소했습니다."));
        const int count = static_cast<int>(std::min<juce::int64>(blockSize, reader->lengthInSamples - position));
        if (!reader->read(&buffer, 0, count, position, true, true))
            return failure("audio_decode", juce::String::fromUTF8("오디오 읽기가 중단되었습니다."));
        for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
            for (int sample = 0; sample < count; ++sample)
                if (!std::isfinite(buffer.getSample(channel, sample)))
                    return failure("audio_decode", juce::String::fromUTF8("유효하지 않은 오디오 샘플이 있습니다."));
        if (!writer->writeFromAudioSampleBuffer(buffer, 0, count))
            return failure("audio_io", juce::String::fromUTF8("WAV 쓰기에 실패했습니다. 디스크 공간을 확인하세요."));
    }
    if (!writer->flush()) return failure("audio_io", juce::String::fromUTF8("WAV 파일을 완료하지 못했습니다."));
    writer.reset();
    if (cancelled && cancelled()) return failure("cancelled", juce::String::fromUTF8("가져오기를 취소했습니다."));
    auto imported = store.importContent(storage::ContentKind::audio, storage::filePath(temporary.getFile()), cancelled);
    if (const auto* error = std::get_if<storage::StoreError>(&imported)) return *error;
    return ImportedAudio { std::get<std::string>(imported),
        { static_cast<int>(reader->sampleRate), static_cast<int>(reader->numChannels), { reader->lengthInSamples } },
        source.getFileNameWithoutExtension().toStdString() };
}

namespace {

project::Id recordingId() { return juce::Uuid().toString().toStdString(); }

void addRecordingCommands(project::Apply& destination, project::Apply source)
{
    destination.commands.insert(destination.commands.end(), std::make_move_iterator(source.commands.begin()),
        std::make_move_iterator(source.commands.end()));
}

project::ClipEditPlan arrangeCycleTake(const ImportedAudio& audio, const project::Project& source, const project::Id& track,
    std::int64_t offset, const CycleCapture& cycle, bool punch, RecordedTakeSelection& selection)
{
    const auto rate = audio.asset.sampleRateHz;
    const auto seconds = project::secondsAtTicks(source, cycle.range.end) - project::secondsAtTicks(source, cycle.range.begin);
    const auto frames = static_cast<std::int64_t>(std::llround(seconds * rate));
    if (frames <= 0 || offset >= audio.asset.length.value)
        return project::ValidationIssues { { "recording", "empty_cycle", "루프 구간에 녹음된 샘플이 없습니다." } };

    project::TakeGroup group;
    group.trackId = track;
    group.captureGroup = cycle.group;
    project::Id active;
    for (auto sample = offset; sample < audio.asset.length.value;) {
        const auto id = recordingId();
        const auto length = std::min(frames, audio.asset.length.value - sample);
        group.audioTakes.emplace(id, project::AudioClip { track, audio.hash, cycle.range.begin, { sample }, { length } });
        group.takeOrder.push_back(id);
        if (active.empty() || length == frames) active = id;

        sample += length;
    }
    selection.take = active;
    const auto& selected = group.audioTakes.at(active);
    const auto start = project::secondsAtTicks(source, selected.position);
    const auto actualEnd = start + static_cast<double>(selected.sourceLength.value) / rate;
    const auto tick = project::ticksAtSeconds(source, actualEnd);
    if (!tick || (punch && *tick <= cycle.range.begin))
        return project::ValidationIssues { { "recording", "empty_cycle", "루프 구간의 녹음 위치를 확정할 수 없습니다." } };

    project::Apply captured;
    const auto end = std::min(cycle.range.end, project::Ticks { std::max(tick->value, cycle.range.begin.value + 1) });
    if (group.audioTakes.size() == 1) {
        captured.commands.emplace_back(project::Put<project::AudioClip> { active, selected });
    } else {
        group.sections.push_back({ active, cycle.range.begin, end, true });
        selection.group = recordingId();
        captured.commands.emplace_back(project::Put<project::TakeGroup> { *selection.group, std::move(group) });
    }

    if (punch) return project::planPunchReplacement(source, track, { cycle.range.begin, end }, std::move(captured), recordingId);
    return captured;
}

}

storage::StoreResult<ImportedRecording> importRecordingTakes(const std::vector<engine::RecordedAudioTake>& takes,
    const project::ProjectSnapshot& source, const juce::File& scratch, storage::ProjectStore& store,
    const std::function<bool()>& cancelled, const AudioCaptureOptions& options)
{
    const auto& model = *source.project;
    if (options.cycle && (!project::validPunchRange(model, options.cycle->range)
        || (options.punch && *options.punch != options.cycle->range)))
        return storage::StoreError { "cycle_range", "루프와 펀치 녹음 구간을 확인해주세요.", {} };

    ImportedRecording result;
    auto& commands = result.edit;
    std::set<std::string> added;
    std::set<project::Id> editedTracks;
    if (takes.empty()) return storage::StoreError { "empty_recording", "등록할 녹음 파일이 없습니다.", {} };
    for (const auto& take : takes) {
        const auto track = model.tracks.find(take.trackId);
        if (track == model.tracks.end() || track->second.kind != project::TrackKind::audio
            || !std::isfinite(take.offsetSeconds) || !std::isfinite(take.lengthSeconds)
            || take.offsetSeconds < 0 || take.lengthSeconds <= 0 || take.offsetSeconds + take.lengthSeconds > 86400)
            return storage::StoreError { "recording_range", "녹음 대상·시간 범위가 유효하지 않습니다.", {} };
        if ((options.cycle || options.punch) && !editedTracks.insert(take.trackId).second)
            return storage::StoreError { "recording_duplicate", "같은 입력의 원본이 여러 개여서 루프 또는 펀치 녹음을 확정할 수 없습니다.", {} };

        auto imported = importAudio(take.file, scratch, store, cancelled);
        if (const auto* error = std::get_if<storage::StoreError>(&imported)) return *error;
        const auto& audio = std::get<ImportedAudio>(imported);
        const auto offset = static_cast<std::int64_t>(std::llround(take.offsetSeconds * audio.asset.sampleRateHz));
        const bool newAsset = !model.assets.contains(audio.hash) && added.insert(audio.hash).second;
        if (newAsset) commands.commands.emplace_back(project::Put<project::AudioAsset> { audio.hash, audio.asset });

        auto& selection = result.selections.emplace_back(RecordedTakeSelection { take.trackId, {}, {} });
        if (options.cycle) {
            auto edit = arrangeCycleTake(audio, model, take.trackId, offset, *options.cycle, options.punch.has_value(), selection);
            if (const auto* issues = std::get_if<project::ValidationIssues>(&edit))
                return storage::StoreError { issues->front().code, issues->front().message, {} };

            addRecordingCommands(commands, std::get<project::Apply>(std::move(edit)));
            continue;
        }

        const auto position = project::ticksAtSeconds(model, take.startSeconds);
        const auto length = static_cast<std::int64_t>(std::llround(take.lengthSeconds * audio.asset.sampleRateHz));
        if (!position || offset >= audio.asset.length.value || length <= 0 || length > audio.asset.length.value - offset + 1)
            return storage::StoreError { "recording_range", "녹음 범위와 완료된 파일의 길이가 일치하지 않습니다.", {} };

        // Duration-to-sample rounding can differ by one frame at the file end.
        const project::AudioClip clip { take.trackId, audio.hash, *position, { offset }, { std::min(length, audio.asset.length.value - offset) } };
        selection.take = recordingId();
        const project::Put<project::AudioClip> put { selection.take, clip };
        if (!options.punch) {
            commands.commands.push_back(put);
            continue;
        }
        auto edit = project::planPunchRecording(model, take.trackId, *options.punch,
            { { project::Put<project::AudioAsset> { audio.hash, audio.asset }, put } }, recordingId);
        if (const auto* issues = std::get_if<project::ValidationIssues>(&edit))
            return storage::StoreError { issues->front().code, issues->front().message, {} };

        auto punchEdit = std::get<project::Apply>(std::move(edit));
        std::erase_if(punchEdit.commands, [](const auto& command) { return std::holds_alternative<project::Put<project::AudioAsset>>(command); });
        addRecordingCommands(commands, std::move(punchEdit));
    }
    return result;
}

storage::StoreResult<ImportedAudio> recoverAudioRecording(const juce::File& source,
    const juce::File& scratch, storage::ProjectStore& store, const std::function<bool()>& cancelled)
{
    const auto failure = [](const char* message) -> storage::StoreResult<ImportedAudio> {
        return storage::StoreError { "recording_recovery", message, {} };
    };
    auto input = source.createInputStream();
    if (!input || input->readInt() != 0x46464952) return failure("복구 가능한 RIFF WAV 파일이 아닙니다. 원본 파일을 보존했습니다.");
    (void)input->readInt();
    if (input->readInt() != 0x45564157) return failure("WAV 서명이 유효하지 않습니다.");
    int channels = 0, rate = 0, frameBytes = 0;
    juce::int64 dataStart = 0;
    while (!input->isExhausted() && input->getPosition() < 1024 * 1024) {
        const auto chunk = input->readInt();
        const auto length = static_cast<juce::uint32>(input->readInt());
        const auto next = input->getPosition() + length + (length % 2);
        if (chunk == 0x20746d66) {
            if (length < 16 || length > 4096 || input->readShort() != 1) return failure("PCM WAV 녹음만 자동 복구할 수 있습니다.");
            channels = static_cast<unsigned short>(input->readShort()); rate = input->readInt();
            (void)input->readInt(); frameBytes = static_cast<unsigned short>(input->readShort());
            if (input->readShort() != 24) return failure("24비트 녹음만 자동 복구할 수 있습니다.");
        } else if (chunk == 0x61746164) {
            dataStart = input->getPosition(); break;
        }
        if (next > input->getTotalLength() || !input->setPosition(next)) return failure("녹음 WAV 헤더가 중단되었습니다.");
    }
    if (dataStart <= 0 || channels < 1 || channels > 2 || rate < 8000 || rate > 384000 || frameBytes != channels * 3)
        return failure("녹음 채널·샘플레이트·데이터 범위가 유효하지 않습니다.");
    const auto available = input->getTotalLength() - dataStart;
    // Our recorder writes metadata before PCM and no footer. A crash can leave
    // a stale nonzero data size, so retain every complete frame actually on disk.
    const auto frames = available / frameBytes;
    if (frames <= 0 || frames > static_cast<juce::int64>(rate) * 86400) return failure("복구할 완전한 오디오 프레임이 없습니다.");
    if (const auto directory = scratch.createDirectory(); directory.failed()) return failure("복구 작업 폴더를 만들 수 없습니다.");
    juce::TemporaryFile repaired(scratch.getChildFile(juce::Uuid().toString() + ".wav"));
    auto output = repaired.getFile().createOutputStream();
    if (!output) return failure("복구 WAV를 만들 수 없습니다.");
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(output.release(), rate, static_cast<unsigned>(channels), 24, {}, 0));
    if (!writer) return failure("복구 WAV 쓰기를 시작할 수 없습니다.");
    std::array<unsigned char, 8192 * 6> raw {};
    juce::AudioBuffer<float> buffer(channels, 8192);
    input->setPosition(dataStart);
    for (juce::int64 frame = 0; frame < frames; frame += 8192) {
        if (cancelled && cancelled()) return storage::StoreError { "cancelled", "녹음 복구를 취소했습니다.", {} };
        const int count = static_cast<int>(std::min<juce::int64>(8192, frames - frame));
        if (input->read(raw.data(), count * frameBytes) != count * frameBytes) return failure("녹음 원본 읽기가 중단되었습니다.");
        for (int sample = 0; sample < count; ++sample)
            for (int channel = 0; channel < channels; ++channel) {
                const auto offset = static_cast<std::size_t>((sample * channels + channel) * 3);
                const int value = raw[offset] | (raw[offset + 1] << 8) | (raw[offset + 2] << 16);
                const int signedValue = (value & 0x800000) ? value - 0x1000000 : value;
                buffer.setSample(channel, sample, static_cast<float>(signedValue) / 8388608.0f);
            }
        if (!writer->writeFromAudioSampleBuffer(buffer, 0, count)) return failure("복구 WAV를 쓰지 못했습니다. 디스크 공간을 확인하세요.");
    }
    if (!writer->flush()) return failure("복구 WAV를 완료하지 못했습니다.");
    writer.reset();
    auto imported = importAudio(repaired.getFile(), scratch, store, cancelled);
    if (auto* audio = std::get_if<ImportedAudio>(&imported)) audio->name = "복구한 부분 녹음";
    return imported;
}

}
