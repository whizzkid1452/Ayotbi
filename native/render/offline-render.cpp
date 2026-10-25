#include "../plugin-host/hosted-plugin.h"
#include "offline-render.h"
#include <cmath>
#include <cstdio>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace ayotbi {
namespace {
constexpr double SAMPLE_RATE = 48000.0;
constexpr int BLOCK_SIZE = 512;
constexpr int MAX_TAIL_FRAMES = 48000 * 10;
constexpr int MAX_LATENCY_FRAMES = 48000 * 10;
constexpr int MAX_SOURCE_FRAMES = 48000 * 480;

OfflineRenderResult failed(const juce::String &message) {
  OfflineRenderResult result;
  result.message = message;
  return result;
}
} // namespace

OfflineRenderJob::OfflineRenderJob(OfflineRenderInput value,
                                  std::unique_ptr<juce::AudioProcessor> isolatedProcessor)
    : input(std::move(value)), processor(std::move(isolatedProcessor)) {}

OfflineRenderJob::~OfflineRenderJob() {
  if (prepared && processor && !input.bypassed)
    processor->releaseResources();
}

juce::String OfflineRenderJob::prepare() {
  const auto frames = input.source ? input.source->lengthFrames() : input.samples.getNumSamples();
  if ((!input.source && input.samples.getNumChannels() != 2) || frames <= 0 ||
      frames > MAX_SOURCE_FRAMES || !std::isfinite(input.outputGain) ||
      input.outputGain < 0 || input.outputGain > 1)
    return juce::String::fromUTF8("내보낼 스테레오 샘플과 올바른 출력 볼륨이 필요합니다.");
  const auto sourceLatency = input.source ? input.source->latencyFrames() : 0;
  if (sourceLatency < 0 || sourceLatency > MAX_LATENCY_FRAMES)
    return juce::String::fromUTF8("트랙 처리 지연이 내보내기 한도 10초를 넘습니다.");
  latency = sourceLatency;
  double reportedTail = input.source ? input.source->tailSeconds() : 0;
  tailTruncated = !std::isfinite(reportedTail) || reportedTail < 0;
  if (processor && !input.bypassed) {
    auto layout = processor->getBusesLayout();
    if (layout.inputBuses.isEmpty() || layout.outputBuses.isEmpty())
      return juce::String::fromUTF8("내보내기는 스테레오 오디오 이펙트만 지원합니다.");
    layout.inputBuses.set(0, juce::AudioChannelSet::stereo());
    layout.outputBuses.set(0, juce::AudioChannelSet::stereo());
    if (!processor->setBusesLayout(layout) || processor->getTotalNumInputChannels() != 2 ||
        processor->getTotalNumOutputChannels() != 2)
      return juce::String::fromUTF8("내보내기용 플러그인의 스테레오 입출력을 열지 못했습니다.");
    processor->setNonRealtime(true);
    processor->setRateAndBufferSizeDetails(SAMPLE_RATE, BLOCK_SIZE);
    processor->prepareToPlay(SAMPLE_RATE, BLOCK_SIZE);
    processor->setStateInformation(input.pluginState.getData(),
                                   static_cast<int>(input.pluginState.getSize()));
    if (hostedPluginFailed(processor.get())) return hostedPluginError(processor.get());
    const auto masterLatency = processor->getLatencySamples();
    if (masterLatency < 0 || masterLatency > MAX_LATENCY_FRAMES ||
        sourceLatency > MAX_LATENCY_FRAMES - masterLatency) {
      processor->releaseResources();
      return juce::String::fromUTF8("플러그인의 지연 시간이 내보내기 한도 10초를 넘습니다.");
    }
    latency += masterLatency;
    const auto masterTail = processor->getTailLengthSeconds();
    tailTruncated = tailTruncated || !std::isfinite(masterTail) || masterTail < 0;
    reportedTail += masterTail;
  }
  tailTruncated = tailTruncated || !std::isfinite(reportedTail) || reportedTail < 0 || reportedTail > 10.0;
  tailFrames = tailTruncated ? MAX_TAIL_FRAMES
                           : static_cast<int>(std::ceil(std::max(0.0, reportedTail) * SAMPLE_RATE));
  prepared = true;
  return {};
}

OfflineRenderResult OfflineRenderJob::render(const juce::File &destination) {
  if (!prepared)
    return failed(juce::String::fromUTF8("내보내기 준비가 끝나지 않았습니다."));
  if (cancelled.load())
    return failed(juce::String::fromUTF8("내보내기를 취소했습니다."));
  if (!destination.hasFileExtension("wav") || destination.isDirectory() ||
      !destination.getParentDirectory().isDirectory())
    return failed(juce::String::fromUTF8("WAV 파일을 저장할 폴더를 확인해 주세요."));

  // Commit only after the complete WAV is closed and synced, in the same directory.
  // A failure before rename leaves any existing destination byte-for-byte intact.
  juce::TemporaryFile temporary(destination, juce::TemporaryFile::useHiddenFile);
  std::unique_ptr<juce::OutputStream> stream = temporary.getFile().createOutputStream();
  if (!stream)
    return failed(juce::String::fromUTF8("WAV 임시 파일을 만들지 못했습니다."));
  chmod(temporary.getFile().getFullPathName().toRawUTF8(), 0600);
  juce::WavAudioFormat wav;
  auto writer = wav.createWriterFor(stream, juce::AudioFormatWriterOptions()
                                                .withSampleRate(SAMPLE_RATE)
                                                .withNumChannels(2)
                                                .withBitsPerSample(24));
  if (!writer)
    return failed(juce::String::fromUTF8("24비트 WAV 쓰기를 시작하지 못했습니다."));

  OfflineRenderResult result;
  const auto sourceFrames = input.source ? input.source->lengthFrames() : input.samples.getNumSamples();
  // Some VST3 effects report a zero tail even while their delay/reverb continues.
  // Probe ten seconds on the isolated instance, retaining signal down to -80 dBFS
  // plus a 10 ms quiet margin. Report when sound remains at the hard limit.
  const auto probeFrames = (processor && !input.bypassed) || (input.source && input.source->hasEffects()) ? MAX_TAIL_FRAMES : 0;
  const auto streamFrames = static_cast<juce::int64>(sourceFrames) + probeFrames + latency;
  juce::AudioBuffer<float> tail(2, probeFrames);
  tail.clear();
  int lastActiveTail = -1;
  juce::AudioBuffer<float> block(2, BLOCK_SIZE);
  juce::MidiBuffer midi;
  auto measureAndClamp = [&result](float value) {
    result.peak = std::max(result.peak, static_cast<double>(std::abs(value)));
    if (std::abs(value) > 1.0f)
      ++result.clippedSamples;
    return juce::jlimit(-1.0f, 1.0f, value);
  };
  for (juce::int64 cursor = 0; cursor < streamFrames; cursor += BLOCK_SIZE) {
    if (cancelled.load())
      return failed(juce::String::fromUTF8("내보내기를 취소했습니다."));
    block.clear();
    const auto sourceCount = static_cast<int>(std::max<juce::int64>(
        0, std::min<juce::int64>(BLOCK_SIZE, sourceFrames - cursor)));
    if (input.source) {
      const auto error = input.source->renderNext(block, BLOCK_SIZE);
      if (error.isNotEmpty()) return failed(error);
    } else if (sourceCount > 0)
      for (int channel = 0; channel < 2; ++channel)
        block.copyFrom(channel, 0, input.samples, channel, static_cast<int>(cursor), sourceCount);
    if (processor && !input.bypassed) {
      midi.clear();
      processor->processBlock(block, midi);
      if (hostedPluginFailed(processor.get())) return failed(hostedPluginError(processor.get()));
      if (processor->getLatencySamples() != latency - (input.source ? input.source->latencyFrames() : 0))
        return failed(juce::String::fromUTF8("렌더 중 플러그인의 지연 시간이 바뀌어 중단했습니다."));
    }
    const auto offset = static_cast<int>(std::max<juce::int64>(0, latency - cursor));
    const auto count = static_cast<int>(std::min<juce::int64>(BLOCK_SIZE, streamFrames - cursor)) - offset;
    if (count <= 0)
      continue;
    for (int channel = 0; channel < 2; ++channel)
      for (int frame = offset; frame < offset + count; ++frame) {
        const auto sample = block.getSample(channel, frame) * input.outputGain;
        if (!std::isfinite(sample))
          return failed(juce::String::fromUTF8("플러그인 출력에 유효하지 않은 값이 있어 중단했습니다."));
        const auto outputFrame = cursor + frame - latency;
        if (outputFrame < sourceFrames) {
          block.setSample(channel, frame, measureAndClamp(sample));
        } else {
          const auto tailIndex = static_cast<int>(outputFrame - sourceFrames);
          tail.setSample(channel, tailIndex, sample);
          if (std::abs(sample) > 0.0001f)
            lastActiveTail = std::max(lastActiveTail, tailIndex);
        }
      }
    const auto writeCount = static_cast<int>(std::max<juce::int64>(
        0, std::min<juce::int64>(count, sourceFrames - (cursor + offset - latency))));
    if (writeCount > 0 && !writer->writeFromAudioSampleBuffer(block, offset, writeCount))
      return failed(juce::String::fromUTF8("WAV 쓰기에 실패했습니다. 저장 공간을 확인해 주세요."));
  }
  const auto detectedTailFrames = lastActiveTail < 0 ? 0 : std::min(probeFrames, lastActiveTail + 1 + 480);
  const auto retainedTailFrames = std::max(tailFrames, detectedTailFrames);
  for (int channel = 0; channel < 2; ++channel)
    for (int frame = 0; frame < retainedTailFrames; ++frame)
      tail.setSample(channel, frame, measureAndClamp(tail.getSample(channel, frame)));
  if (retainedTailFrames > 0 && !writer->writeFromAudioSampleBuffer(tail, 0, retainedTailFrames))
    return failed(juce::String::fromUTF8("WAV 잔향을 저장하지 못했습니다."));
  result.frames = static_cast<juce::int64>(sourceFrames) + retainedTailFrames;
  result.tailTruncated = tailTruncated || lastActiveTail >= MAX_TAIL_FRAMES - 480;
  if (!writer->flush())
    return failed(juce::String::fromUTF8("WAV 파일을 마무리하지 못했습니다."));
  writer.reset();
  const auto descriptor = ::open(temporary.getFile().getFullPathName().toRawUTF8(), O_RDONLY);
  if (descriptor < 0)
    return failed(juce::String::fromUTF8("WAV 저장 상태를 확인하지 못했습니다."));
  const auto synced = ::fsync(descriptor) == 0;
  ::close(descriptor);
  if (!synced || cancelled.load() ||
      std::rename(temporary.getFile().getFullPathName().toRawUTF8(),
                  destination.getFullPathName().toRawUTF8()) != 0)
    return failed(juce::String::fromUTF8("WAV 저장에 실패했습니다. 기존 파일은 보존됩니다."));
  result.succeeded = true;
  return result;
}

std::shared_ptr<OfflineRenderJob> prepareOfflineRender(OfflineRenderInput input,
                                                    juce::String &error) {
  std::unique_ptr<juce::AudioPluginInstance> plugin;
  if (input.pluginDescription && !input.bypassed) {
    plugin = createHostedPlugin(*input.pluginDescription, SAMPLE_RATE, BLOCK_SIZE, true, error);
    if (!plugin) {
      error = juce::String::fromUTF8("내보내기용 플러그인을 열지 못했습니다: ") + error;
      return {};
    }
  }
  auto job = std::make_shared<OfflineRenderJob>(std::move(input), std::move(plugin));
  error = job->prepare();
  return error.isEmpty() ? job : nullptr;
}
} // namespace ayotbi
