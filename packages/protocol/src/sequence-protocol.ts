import { z } from "zod";
import { sampleEditsSchema } from "./sample-edits";

const assetId = z.string().regex(/^[a-f0-9]{64}$/);
const padIndex = z.number().int().min(0).max(15);
const clipId = z.string().regex(/^[a-zA-Z0-9_-]{1,128}$/);
const velocity = z.number().min(0).max(1);
const regionEdits = sampleEditsSchema.nullable().optional();
const placement = {
  edits: regionEdits,
  clipId,
  assetId,
  trackIndex: z.number().int().min(1).max(7),
  startTick: z.number().int().min(0).max(30719),
  lengthTicks: z.number().int().min(1).max(30720),
};

export const sequenceOperations = [
  z.strictObject({
    type: z.literal("sequence.setEnabled"),
    enabled: z.boolean(),
  }),
  z.strictObject({
    type: z.literal("sequence.setTempo"),
    tempoBpm: z.number().min(20).max(300),
  }),
  z.strictObject({
    type: z.literal("sequence.assignPad"),
    padIndex,
    assetId,
    edits: regionEdits,
  }),
  z.strictObject({ type: z.literal("sequence.clearPad"), padIndex }),
  z.strictObject({
    type: z.literal("sequence.setStep"),
    padIndex,
    step: z.number().int().min(0).max(127),
    velocity,
  }),
  z
    .strictObject({ type: z.literal("sequence.placeClip"), ...placement })
    .refine(
      (clip) => clip.startTick + clip.lengthTicks <= 30720,
      "클립이 8마디 범위를 초과",
    ),
  z.strictObject({ type: z.literal("sequence.removeClip"), clipId }),
] as const;

export const sequenceSnapshotSchema = z.strictObject({
  enabled: z.boolean(),
  tempoBpm: z.number().min(20).max(300),
  pads: z
    .array(
      z
        .strictObject({
          assetId: z.union([assetId, z.literal("")]),
          steps: z.array(velocity).length(128),
          edits: regionEdits,
        })
        .refine(
          (pad) =>
            pad.assetId !== "" ||
            (!pad.edits && pad.steps.every((step) => step === 0)),
          "비어 있는 패드의 패턴",
        ),
    )
    .length(16),
  clips: z
    .array(
      z
        .strictObject(placement)
        .refine(
          (clip) => clip.startTick + clip.lengthTicks <= 30720,
          "클립이 8마디 범위를 초과",
        ),
    )
    .max(128)
    .refine(
      (clips) =>
        new Set(clips.map((clip) => clip.clipId)).size === clips.length,
      "클립 식별자 중복",
    ),
});

export type SequenceSnapshot = z.infer<typeof sequenceSnapshotSchema>;
