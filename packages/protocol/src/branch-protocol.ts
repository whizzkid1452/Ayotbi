import { z } from "zod";

const branchId = z.string().min(1).max(128);
const candidateId = z.enum(["a", "b", "c"]);
export const branchRecipeSchema = z
  .strictObject({
    recipeVersion: z.literal(1),
    seed: z.number().int().min(0).max(4294967295),
    padIndex: z.number().int().min(0).max(15),
    startBar: z.number().int().min(0).max(7),
    barCount: z.number().int().min(1).max(8),
    projectId: branchId,
    baselineRevision: z.number().int().min(0).max(Number.MAX_SAFE_INTEGER),
  })
  .refine((recipe) => recipe.startBar + recipe.barCount <= 8);
export const branchOperationSchemas = [
  z
    .strictObject({
      type: z.literal("branch.generate"),
      padIndex: z.number().int().min(0).max(15),
      startBar: z.number().int().min(0).max(7),
      barCount: z.number().int().min(1).max(8),
      seed: z.number().int().min(0).max(4294967295),
    })
    .refine((request) => request.startBar + request.barCount <= 8),
  z.strictObject({
    type: z.literal("branch.preview"),
    branchId,
    candidateId: z.enum(["original", "a", "b", "c"]),
  }),
  z.strictObject({ type: z.literal("branch.stopPreview"), branchId }),
  z.strictObject({
    type: z.literal("branch.select"),
    branchId,
    candidateId,
    recipe: branchRecipeSchema,
  }),
  z.strictObject({ type: z.literal("branch.cancel"), branchId }),
] as const;

export const branchSnapshotSchema = z.strictObject({
  branchId,
  projectId: branchId,
  baselineRevision: z.number().int().min(0).max(Number.MAX_SAFE_INTEGER),
  recipeVersion: z.literal(1),
  seed: z.number().int().min(0).max(4294967295),
  padIndex: z.number().int().min(0).max(15),
  startBar: z.number().int().min(0).max(7),
  barCount: z.number().int().min(1).max(8),
  status: z.enum(["rendering", "ready", "failed", "cancelled", "selected"]),
  message: z.string(),
  preview: z.enum(["", "original", "a", "b", "c"]),
  candidates: z
    .array(
      z.strictObject({
        candidateId: z.enum(["original", "a", "b", "c"]),
        title: z.string(),
        changeCount: z.number().int().min(0).max(128),
        frames: z.number().int().nonnegative(),
        rms: z.number().nonnegative(),
        matchedRms: z.number().nonnegative(),
        comparisonGain: z.number().min(0).max(1),
        peak: z.number().nonnegative(),
      }),
    )
    .max(4),
});
export type BranchSnapshot = z.infer<typeof branchSnapshotSchema>;
