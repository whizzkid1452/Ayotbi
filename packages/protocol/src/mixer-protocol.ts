import { z } from "zod";

const trackIndex = z.number().int().min(0).max(7);
const normalized = z.number().min(0).max(1);
const trackMixShape = {
  gain: normalized,
  pan: z.number().min(-1).max(1),
  muted: z.boolean(),
  solo: z.boolean(),
};
export const mixerOperationSchemas = [
  z.strictObject({
    type: z.literal("mixer.setTrack"),
    trackIndex,
    ...trackMixShape,
  }),
  z.strictObject({ type: z.literal("track.choosePlugin"), trackIndex }),
  z.strictObject({ type: z.literal("track.openPluginEditor"), trackIndex }),
  z.strictObject({ type: z.literal("track.removePlugin"), trackIndex }),
  z.strictObject({
    type: z.literal("track.setPluginBypass"),
    trackIndex,
    bypassed: z.boolean(),
  }),
  z.strictObject({
    type: z.literal("track.setPluginParameter"),
    trackIndex,
    index: z.number().int().min(0).max(65535),
    value: normalized,
  }),
] as const;

export const mixerTrackSchema = z.strictObject({
  trackIndex,
  ...trackMixShape,
  compensationFrames: z.number().int().min(0).max(96000),
  plugin: z
    .strictObject({
      name: z.string(),
      manufacturer: z.string(),
      version: z.string(),
      bypassed: z.boolean(),
      latencyFrames: z.number().int(),
      parameters: z.array(
        z.strictObject({
          index: z.number().int().nonnegative(),
          name: z.string(),
          value: normalized,
        }),
      ),
    })
    .nullable(),
});
export const mixerSnapshotSchema = z.strictObject({
  tracks: z
    .array(mixerTrackSchema)
    .length(8)
    .refine((tracks) =>
      tracks.every((track, index) => track.trackIndex === index),
    ),
  pluginCount: z.number().int().min(0).max(4),
  legacyMaster: z.boolean(),
  latencyFrames: z.number().int().min(0).max(96000),
  error: z.string(),
});
export type MixerSnapshot = z.infer<typeof mixerSnapshotSchema>;
export type MixerTrack = z.infer<typeof mixerTrackSchema>;
