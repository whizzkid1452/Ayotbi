#include "AudioImport.h"

#include <cmath>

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
    auto imported = store.importContent(storage::ContentKind::audio,
        temporary.getFile().getFullPathName().toStdString(), cancelled);
    if (const auto* error = std::get_if<storage::StoreError>(&imported)) return *error;
    return ImportedAudio { std::get<std::string>(imported),
        { static_cast<int>(reader->sampleRate), static_cast<int>(reader->numChannels), { reader->lengthInSamples } },
        source.getFileNameWithoutExtension().toStdString() };
}

}
