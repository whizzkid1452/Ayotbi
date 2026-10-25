#include "track-render-source.h"

namespace ayotbi {
TrackRenderSource::TrackRenderSource(std::unique_ptr<PreparedSequence> graph,
                                   juce::AudioBuffer<float> preview,
                                   std::unique_ptr<TrackPluginRack> rack)
    : rack(std::move(rack)), preview(std::move(preview)) {
  useSequence = graph && graph->document.enabled;
  if (useSequence) {
    sourceFrames = graph->loopFrames;
    sequence.setGraph(std::move(graph));
  } else
    sourceFrames = this->preview.getNumSamples();
  for (auto &track : tracks) track.setSize(2, 256);
  mixed.setSize(2, 256);
}

juce::String TrackRenderSource::renderNext(juce::AudioBuffer<float> &output, int frames) {
  for (int offset = 0; offset < frames; offset += 256) {
    const auto count = std::min(256, frames - offset);
    for (auto &track : tracks) track.clear();
    for (int frame = 0; frame < count; ++frame, ++cursor) {
      if (cursor >= sourceFrames) continue;
      if (useSequence) {
        SequenceRenderer::TrackFrame inputs;
        sequence.renderNextFrame(inputs);
        for (int track = 0; track < mixerTrackCount; ++track)
          for (int channel = 0; channel < 2; ++channel)
            tracks[track].setSample(channel, frame, inputs[track][channel]);
      } else
        for (int channel = 0; channel < 2; ++channel)
          tracks[0].setSample(channel, frame, preview.getSample(channel, static_cast<int>(cursor)));
    }
    rack->process(tracks, mixed, count);
    if (rack->hostFailed()) return rack->hostError();
    if (!rack->latenciesMatch())
      return juce::String::fromUTF8("렌더 중 트랙 플러그인의 지연이 바뀌어 중단했습니다.");
    for (int channel = 0; channel < 2; ++channel)
      output.copyFrom(channel, offset, mixed, channel, 0, count);
  }
  return {};
}
} // namespace ayotbi
