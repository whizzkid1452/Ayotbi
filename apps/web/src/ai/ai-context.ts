import type { BridgeSnapshot } from "@ayotbi/protocol";
import {
  aiContextSchema,
  type AiContext,
  type AiOperation,
} from "@ayotbi/protocol/ai";

export function createAiContext(
  snapshot: BridgeSnapshot,
  selection: AiContext["selection"],
): AiContext {
  const publicPlugin = (plugin: BridgeSnapshot["plugin"]) =>
    plugin
      ? {
          name: plugin.name,
          manufacturer: plugin.manufacturer,
          version: plugin.version,
          bypassed: plugin.bypassed,
          parameters: plugin.parameters
            .slice(0, 128)
            .map(({ index, name, value }) => ({ index, name, value })),
        }
      : null;
  const capabilities: AiOperation["type"][] = ["output.setGain"];
  if (snapshot.sample?.edits && snapshot.sample.originalFrames)
    capabilities.push("sample.setEdits");
  if (snapshot.sequence)
    capabilities.push("sequence.setTempo", "sequence.setStep");
  if (snapshot.plugin)
    capabilities.push("plugin.setParameter", "plugin.setBypass");
  if (snapshot.mixer)
    capabilities.push(
      "mixer.setTrack",
      "track.setPluginParameter",
      "track.setPluginBypass",
    );
  return aiContextSchema.parse({
    projectId: snapshot.projectId,
    revision: snapshot.revision,
    capabilities,
    selection,
    outputGain: snapshot.outputGain,
    sample:
      snapshot.sample?.edits && snapshot.sample.originalFrames
        ? {
            originalFrames: snapshot.sample.originalFrames,
            edits: snapshot.sample.edits,
          }
        : null,
    masterPlugin: publicPlugin(snapshot.plugin),
    sequence: snapshot.sequence
      ? {
          tempoBpm: snapshot.sequence.tempoBpm,
          pads: snapshot.sequence.pads.map((pad) => ({
            assigned: !!pad.assetId,
            steps: [...pad.steps],
          })),
          clips: snapshot.sequence.clips.map(
            ({ clipId, trackIndex, startTick, lengthTicks }) => ({
              clipId,
              trackIndex,
              startTick,
              lengthTicks,
            }),
          ),
        }
      : null,
    tracks:
      snapshot.mixer?.tracks.map(({ gain, pan, muted, solo, plugin }) => ({
        gain,
        pan,
        muted,
        solo,
        plugin: publicPlugin(plugin),
      })) ?? [],
    locks: snapshot.locks ?? [],
  });
}
