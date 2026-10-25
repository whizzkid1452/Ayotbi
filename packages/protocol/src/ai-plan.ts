import { z } from "zod";
import { sampleEditsSchema } from "./sample-edits.ts";

const identifier = z.string().regex(/^[a-zA-Z0-9_-]{1,128}$/);
const requestId = z.string().regex(/^[a-zA-Z0-9_-]{1,64}$/);
const revision = z.number().int().min(0).max(Number.MAX_SAFE_INTEGER);
const normalized = z.number().min(0).max(1);
const trackIndex = z.number().int().min(0).max(7);
const parameterIndex = z.number().int().min(0).max(65535);
export const AI_API_URL = "http://127.0.0.1:45822";
export const AI_MODEL = "gpt-5.4-mini-2026-03-17";
export const AI_MAX_OUTPUT_TOKENS = 8192;
export const AI_MAX_BODY_BYTES = 64 * 1024;

export function containsSensitiveAiText(text: string) {
  return /(?:file:\/\/|data:audio|(?:^|\s)(?:~\/|\/[a-zA-Z0-9_.-]+\/)|[A-Za-z]:\\|\bBearer\s|\bsk-[a-zA-Z0-9_-]+|-----BEGIN|[A-Za-z0-9+/]{120,}={0,2})/m.test(
    text,
  );
}
const publicLabel = z
  .string()
  .min(1)
  .max(120)
  .refine((value) => !containsSensitiveAiText(value));
export const aiPluginIdentitySchema = z.strictObject({
  name: publicLabel,
  manufacturer: publicLabel,
  version: z
    .string()
    .max(80)
    .refine((value) => !containsSensitiveAiText(value)),
});
const pluginParameter = z.strictObject({
  index: parameterIndex,
  name: publicLabel,
  value: normalized,
});
const publicPlugin = aiPluginIdentitySchema.extend({
  bypassed: z.boolean(),
  parameters: z.array(pluginParameter).max(128),
});

export const aiOperationSchema = z.discriminatedUnion("type", [
  z.strictObject({ type: z.literal("output.setGain"), value: normalized }),
  z.strictObject({
    type: z.literal("sample.setEdits"),
    edits: sampleEditsSchema,
  }),
  z.strictObject({
    type: z.literal("sequence.setTempo"),
    tempoBpm: z.number().min(20).max(300),
  }),
  z.strictObject({
    type: z.literal("sequence.setStep"),
    padIndex: z.number().int().min(0).max(15),
    step: z.number().int().min(0).max(127),
    velocity: normalized,
  }),
  z.strictObject({
    type: z.literal("mixer.setTrack"),
    trackIndex,
    gain: normalized,
    pan: z.number().min(-1).max(1),
    muted: z.boolean(),
    solo: z.boolean(),
  }),
  z.strictObject({
    type: z.literal("plugin.setParameter"),
    index: parameterIndex,
    value: normalized,
    plugin: aiPluginIdentitySchema,
    parameterName: publicLabel,
  }),
  z.strictObject({
    type: z.literal("plugin.setBypass"),
    bypassed: z.boolean(),
    plugin: aiPluginIdentitySchema,
  }),
  z.strictObject({
    type: z.literal("track.setPluginParameter"),
    trackIndex,
    index: parameterIndex,
    value: normalized,
    plugin: aiPluginIdentitySchema,
    parameterName: publicLabel,
  }),
  z.strictObject({
    type: z.literal("track.setPluginBypass"),
    trackIndex,
    bypassed: z.boolean(),
    plugin: aiPluginIdentitySchema,
  }),
]);
export type AiOperation = z.infer<typeof aiOperationSchema>;
export const aiOperationTypes = aiOperationSchema.options.map(
  (option) => option.shape.type.value,
);
export const aiPlanSchema = z.strictObject({
  format: z.literal("ayotbi.ai-plan"),
  schemaVersion: z.literal(1),
  requestId,
  projectId: identifier,
  expectedRevision: revision,
  operations: z.array(aiOperationSchema).min(1).max(128),
});
export type AiPlan = z.infer<typeof aiPlanSchema>;

export const aiContextSchema = z.strictObject({
  projectId: identifier,
  revision,
  capabilities: z
    .array(
      z.enum(
        aiOperationTypes as [AiOperation["type"], ...AiOperation["type"][]],
      ),
    )
    .max(aiOperationTypes.length),
  selection: z.strictObject({
    trackIndex: trackIndex.nullable(),
    padIndex: z.number().int().min(0).max(15).nullable(),
    clipId: identifier.nullable(),
  }),
  outputGain: normalized,
  sample: z
    .strictObject({
      originalFrames: z
        .number()
        .int()
        .min(1)
        .max(48000 * 120),
      edits: sampleEditsSchema,
    })
    .nullable(),
  masterPlugin: publicPlugin.nullable(),
  sequence: z
    .strictObject({
      tempoBpm: z.number().min(20).max(300),
      pads: z
        .array(
          z.strictObject({
            assigned: z.boolean(),
            steps: z.array(normalized).length(128),
          }),
        )
        .length(16),
      clips: z
        .array(
          z.strictObject({
            clipId: identifier,
            trackIndex: z.number().int().min(1).max(7),
            startTick: z.number().int().min(0).max(30719),
            lengthTicks: z.number().int().min(1).max(30720),
          }),
        )
        .max(128),
    })
    .nullable(),
  tracks: z
    .array(
      z.strictObject({
        gain: normalized,
        pan: z.number().min(-1).max(1),
        muted: z.boolean(),
        solo: z.boolean(),
        plugin: publicPlugin.nullable(),
      }),
    )
    .max(8),
  locks: z
    .array(
      z.strictObject({
        type: z.enum(["track", "pad", "clip"]),
        id: identifier,
      }),
    )
    .max(152),
});
export type AiContext = z.infer<typeof aiContextSchema>;
export const aiPlanRequestSchema = z.strictObject({
  requestId,
  prompt: z
    .string()
    .trim()
    .min(1)
    .max(4000)
    .refine((value) => !containsSensitiveAiText(value)),
  context: aiContextSchema,
});
export type AiPlanRequest = z.infer<typeof aiPlanRequestSchema>;

// Every property is required; null/empty values express the non-plan branches.
export const aiModelReplySchema = z.strictObject({
  kind: z.enum(["plan", "clarify", "unsupported"]),
  summary: z.string().min(1).max(500),
  question: z.string().max(300),
  operations: z.array(aiOperationSchema).max(128),
});
export type AiModelReply = z.infer<typeof aiModelReplySchema>;
export const aiUsageSchema = z.strictObject({
  model: z.string(),
  inputTokens: z.number().int().nonnegative(),
  cachedInputTokens: z.number().int().nonnegative(),
  outputTokens: z.number().int().nonnegative(),
  reasoningTokens: z.number().int().nonnegative(),
  estimatedUsd: z.number().nonnegative().nullable(),
  pricingDate: z.literal("2026-10-26"),
  serviceTier: z.string(),
});
export type AiUsage = z.infer<typeof aiUsageSchema>;
export const aiPlanResponseSchema = z.strictObject({
  requestId,
  status: z.enum([
    "pending",
    "plan",
    "clarify",
    "unsupported",
    "refused",
    "failed",
  ]),
  summary: z.string(),
  question: z.string(),
  plan: aiPlanSchema.nullable(),
  usage: aiUsageSchema.nullable(),
  code: z.string(),
});
export type AiPlanResponse = z.infer<typeof aiPlanResponseSchema>;

export function validateAiReply(
  reply: AiModelReply,
  request: AiPlanRequest,
): string | null {
  if (reply.kind !== "plan")
    return reply.operations.length === 0 &&
      (reply.kind !== "clarify" || reply.question.length > 0)
      ? null
      : "INVALID_PLAN_BRANCH";
  if (!reply.operations.length || reply.question.length > 0)
    return "INVALID_PLAN_BRANCH";
  const targets = new Set<string>();
  for (const operation of reply.operations) {
    const target = `${operation.type}:${"trackIndex" in operation ? operation.trackIndex : ""}:${"index" in operation ? operation.index : ""}:${"padIndex" in operation ? operation.padIndex : ""}:${"step" in operation ? operation.step : ""}`;
    if (targets.has(target)) return "DUPLICATE_TARGET";
    targets.add(target);
    if (!request.context.capabilities.includes(operation.type))
      return "UNSUPPORTED_OPERATION";
    if (
      operation.type === "sample.setEdits" &&
      (!request.context.sample ||
        operation.edits.endFrame > request.context.sample.originalFrames)
    )
      return "SAMPLE_RANGE";
    if (
      operation.type === "sequence.setStep" &&
      !request.context.sequence?.pads[operation.padIndex]?.assigned
    )
      return "PAD_UNASSIGNED";
    if (
      operation.type === "mixer.setTrack" &&
      !request.context.tracks[operation.trackIndex]
    )
      return "TRACK_UNAVAILABLE";
    if ("plugin" in operation) {
      const current =
        "trackIndex" in operation
          ? request.context.tracks[operation.trackIndex]?.plugin
          : request.context.masterPlugin;
      if (
        !current ||
        ["name", "manufacturer", "version"].some(
          (key) =>
            current[key as keyof typeof operation.plugin] !==
            operation.plugin[key as keyof typeof operation.plugin],
        )
      )
        return "PLUGIN_IDENTITY";
      if (
        "index" in operation &&
        !current.parameters.some(
          (parameter) =>
            parameter.index === operation.index &&
            parameter.name === operation.parameterName,
        )
      )
        return "PARAMETER_IDENTITY";
    }
  }
  return null;
}
