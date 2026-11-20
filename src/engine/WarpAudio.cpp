#include "WarpAudio.h"

#include "project/AudioClipEdit.h"
#include "project/ClipLoop.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>
#include <tuple>

namespace ayotbi::engine {
namespace te = tracktion::engine;
namespace {

struct AudioSpan {
    std::int64_t first, sourceFrames, outputFrames;
    auto operator<=>(const AudioSpan&) const = default;
};

std::vector<AudioSpan> warpSpans(const project::Project& model, const project::AudioClip& clip, double sampleRate)
{
    const auto start = project::secondsAtTicks(model, clip.position);
    const auto end = project::audioClipSecondsAtSample(model, clip, clip.playbackLength().value);
    std::vector<std::int64_t> tempoBoundaries;
    for (const auto& tempo : model.tempoMap) {
        const auto seconds = project::secondsAtTicks(model, tempo.position);
        if (seconds > start && seconds < end)
            tempoBoundaries.push_back(std::llround(project::audioClipSampleAtSeconds(model, clip, seconds)));
    }

    std::vector<AudioSpan> spans;
    std::int64_t outputStart = 0;
    project::visitClipWindows(clip.sourceLength, clip.loop, [&](const project::ClipWindow<project::Samples>& window) {
        const auto sourceStart = clip.sourceOffset.value + window.source.value;
        const auto playbackStart = window.playback.value;
        std::vector<std::int64_t> boundaries { window.length.value };
        for (auto it = std::ranges::upper_bound(clip.warp, project::Samples { sourceStart }, {}, &project::WarpAnchor::source);
             it != clip.warp.end() && it->source.value - sourceStart < window.length.value; ++it)
            boundaries.push_back(it->source.value - sourceStart);
        for (auto tick = std::ranges::upper_bound(tempoBoundaries, playbackStart);
             tick != tempoBoundaries.end() && *tick - playbackStart < window.length.value; ++tick)
            boundaries.push_back(*tick - playbackStart);

        std::ranges::sort(boundaries);
        std::int64_t previous = 0;
        for (const auto boundary : boundaries) {
            if (boundary == previous) continue;
            const auto seconds = project::audioClipSecondsAtSample(model, clip, playbackStart + boundary);
            const auto outputEnd = std::llround((seconds - start) * sampleRate);
            if (outputEnd > outputStart)
                spans.push_back({ sourceStart + previous, boundary - previous, outputEnd - outputStart });
            previous = boundary;
            outputStart = outputEnd;
        }
    });
    return spans;
}

void writeSpan(const AudioSpan& span, juce::AudioFormatReader& reader, juce::AudioFormatWriter& writer)
{
    if (span.sourceFrames == span.outputFrames) {
        if (!writer.writeFromAudioReader(reader, span.first, span.sourceFrames)) throw std::runtime_error("Cannot copy warp audio");
        return;
    }

    // Keep the waveform at each pinned attack inside half of SoundTouch Better's 60 ms analysis window.
    // The shared bounds leave stretchable material even between closely spaced markers.
    const auto guard = std::min({ static_cast<std::int64_t>(std::llround(reader.sampleRate * 0.030)),
        span.sourceFrames / 4, span.outputFrames / 4 });
    const auto overlap = guard / 3;
    const auto coreSource = span.sourceFrames - 2 * guard;
    const auto coreOutput = span.outputFrames - 2 * guard;
    if (guard && !writer.writeFromAudioReader(reader, span.first, guard)) throw std::runtime_error("Cannot read pinned attack");

    constexpr int block = 1024;
    const auto channels = static_cast<int>(reader.numChannels);
    te::TimeStretcher stretch;
    stretch.initialise(reader.sampleRate, block, channels, te::TimeStretcher::soundtouchBetter, {}, false);
    const auto ratio = static_cast<float>(static_cast<double>(coreOutput) / static_cast<double>(coreSource));
    if (!stretch.isInitialised() || !stretch.setSpeedAndPitch(ratio, 0))
        throw std::runtime_error("Warp time stretching is unavailable");

    juce::AudioBuffer<float> input(channels, block), output(channels, block), dry(channels, block);
    std::int64_t consumed = 0, written = 0;
    while (written < coreOutput) {
        int produced = 0;
        if (consumed < coreSource) {
            const int needed = std::min(stretch.getFramesNeeded(), block);
            const int count = static_cast<int>(std::min<std::int64_t>(needed, coreSource - consumed));
            if (count > 0 && !reader.read(&input, 0, count, span.first + guard + consumed, true, true))
                throw std::runtime_error("Cannot read the original WAV for this warp marker");
            produced = stretch.processData(input.getArrayOfReadPointers(), count, output.getArrayOfWritePointers());
            if (count == 0 && produced == 0) throw std::runtime_error("Warp stretch ratio cannot be processed");
            consumed += count;
        } else {
            produced = stretch.flush(output.getArrayOfWritePointers());
            if (produced == 0) {
                // SoundTouch rounds a span using a float speed ratio. Quantise its final fractional frame.
                if (coreOutput - written > 1) throw std::runtime_error("Warp audio ended before the requested marker");
                output.clear();
                produced = 1;
            }
        }

        const int count = static_cast<int>(std::min<std::int64_t>(produced, coreOutput - written));
        const auto blend = [&](int offset, int length, std::int64_t sourceFrame, double firstWet, double step) {
            if (length == 0) return;
            if (!reader.read(&dry, 0, length, sourceFrame, true, true)) throw std::runtime_error("Cannot read warp crossfade");
            for (int channel = 0; channel < channels; ++channel) {
                auto* samples = output.getWritePointer(channel, offset);
                const auto* original = dry.getReadPointer(channel);
                for (int i = 0; i < length; ++i) {
                    const auto wet = static_cast<float>(firstWet + i * step);
                    samples[i] = original[i] + wet * (samples[i] - original[i]);
                }
            }
        };
        if (overlap > 0 && written < overlap) {
            const int length = static_cast<int>(std::min<std::int64_t>(count, overlap - written));
            blend(0, length, span.first + guard + written, static_cast<double>(written) / overlap, 1.0 / overlap);
        }
        if (overlap > 0 && written + count > coreOutput - overlap) {
            const auto frame = std::max(written, coreOutput - overlap);
            const int offset = static_cast<int>(frame - written);
            blend(offset, count - offset, span.first + span.sourceFrames - guard - (coreOutput - frame),
                static_cast<double>(coreOutput - frame) / overlap, -1.0 / overlap);
        }
        if (count && !writer.writeFromAudioSampleBuffer(output, 0, count)) throw std::runtime_error("Cannot write warp audio");
        written += count;
    }
    if (guard && !writer.writeFromAudioReader(reader, span.first + span.sourceFrames - guard, guard))
        throw std::runtime_error("Cannot read pinned attack");
}

}

PreparedWarpAudio::~PreparedWarpAudio()
{
    engine_.getAudioFileManager().releaseFile(te::AudioFile(engine_, file()));
}

std::shared_ptr<PreparedWarpAudio> prepareWarpAudio(te::Engine& engine, const project::Project& model,
    const project::AudioClip& clip, juce::AudioFormatReader& reader)
{
    using Key = std::tuple<te::Engine*, std::string, std::vector<AudioSpan>>;
    // Project edits and native clip preparation share the JUCE message thread.
    static std::map<Key, std::weak_ptr<PreparedWarpAudio>> files;
    std::erase_if(files, [](const auto& entry) { return entry.second.expired(); });
    Key key { &engine, clip.assetHash, warpSpans(model, clip, reader.sampleRate) };
    if (const auto found = files.find(key); found != files.end())
        if (auto live = found->second.lock()) return live;

    auto temporary = std::make_shared<PreparedWarpAudio>(engine);
    juce::WavAudioFormat format;
    auto stream = temporary->file().createOutputStream();
    if (!stream) throw std::runtime_error("Cannot create the temporary warp WAV");
    std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(stream.get(), reader.sampleRate, reader.numChannels, 32, {}, 0));
    if (!writer) throw std::runtime_error("Cannot initialise the warp WAV writer");
    stream.release();

    for (const auto& span : std::get<2>(key)) writeSpan(span, reader, *writer);
    if (!writer->flush()) throw std::runtime_error("Cannot finish the temporary warp WAV");
    writer.reset();
    files.emplace(std::move(key), temporary);
    return temporary;
}

}
