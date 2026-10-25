import {
  projectV2OperationSchemas,
  projectAssetMetadataSchema,
} from "./project-v2";
import { aiPlanSchema } from "./ai-plan";
import {
  branchOperationSchemas,
  branchSnapshotSchema,
} from "./branch-protocol";
import { mixerOperationSchemas, mixerSnapshotSchema } from "./mixer-protocol";
import { z } from "zod";
import { sampleEditsSchema } from "./sample-edits";
export { sampleEditsSchema, type SampleEdits } from "./sample-edits";
import {
  intentLockOperationSchema,
  intentLocksSchema,
} from "./intent-lock-protocol";
export type { IntentLockTarget } from "./intent-lock-protocol";
import {
  sequenceOperations,
  sequenceSnapshotSchema,
} from "./sequence-protocol";
export type { SequenceSnapshot } from "./sequence-protocol";

export const PROTOCOL_VERSION = 4;
export const BRIDGE_URL = "http://127.0.0.1:45821";
const revision = z.number().int().min(0).max(Number.MAX_SAFE_INTEGER);
const identifier = z.string().min(1).max(128);
export const bridgeProjectIdSchema = z.string().regex(/^bridge-[a-f0-9]{32}$/);
const normalizedValue = z.number().min(0).max(1);

export const commandOperationSchema = z.discriminatedUnion("type", [
  z.strictObject({
    type: z.literal("project.applyAiPlan"),
    plan: aiPlanSchema,
  }),
  ...projectV2OperationSchemas,
  ...branchOperationSchemas,
  ...mixerOperationSchemas,
  z.strictObject({ type: z.literal("plugin.remove") }),
  ...sequenceOperations,
  intentLockOperationSchema,
  z.strictObject({ type: z.literal("transport.play") }),
  z.strictObject({ type: z.literal("transport.stop") }),
  z.strictObject({ type: z.literal("output.setGain"), value: normalizedValue }),
  z.strictObject({ type: z.literal("sample.choose") }),
  z.strictObject({
    type: z.literal("sample.useAsset"),
    assetId: z.string().regex(/^[a-f0-9]{64}$/),
  }),
  z.strictObject({
    type: z.literal("sample.setEdits"),
    edits: sampleEditsSchema,
  }),
  z.strictObject({ type: z.literal("plugin.choose") }),
  z.strictObject({ type: z.literal("plugin.openEditor") }),
  z.strictObject({
    type: z.literal("plugin.setParameter"),
    index: z.number().int().min(0).max(65535),
    value: normalizedValue,
  }),
  z.strictObject({
    type: z.literal("plugin.setBypass"),
    bypassed: z.boolean(),
  }),
  z.strictObject({ type: z.literal("project.undo") }),
  z.strictObject({ type: z.literal("project.redo") }),
  z.strictObject({ type: z.literal("project.exportWav") }),
  z.strictObject({ type: z.literal("project.savePackage") }),
  z.strictObject({ type: z.literal("project.openPackage") }),
]);

export const bridgeCommandSchema = z.strictObject({
  protocolVersion: z.literal(PROTOCOL_VERSION),
  projectId: bridgeProjectIdSchema,
  commandId: identifier,
  expectedRevision: revision,
  operation: commandOperationSchema,
});

export const pluginParameterSchema = z.strictObject({
  index: z.number().int().nonnegative(),
  name: z.string(),
  value: normalizedValue,
});

export const exportStatusSchema = z.discriminatedUnion("status", [
  z.strictObject({ status: z.literal("choosing") }),
  z.strictObject({ status: z.literal("rendering"), sourceRevision: revision }),
  z.strictObject({
    status: z.literal("succeeded"),
    sourceRevision: revision,
    fileName: z.string().min(1),
    frames: z.number().int().positive(),
    peak: z.number().nonnegative(),
    clippedSamples: z.number().int().nonnegative(),
    tailTruncated: z.boolean(),
  }),
  z.strictObject({ status: z.literal("failed"), message: z.string() }),
]);

const projectFileAction = z.enum(["save", "open"]);
export const projectFilesStatusSchema = z.discriminatedUnion("status", [
  z.strictObject({ status: z.literal("choosing"), action: projectFileAction }),
  z.strictObject({ status: z.literal("saving"), action: z.literal("save") }),
  z.strictObject({ status: z.literal("opening"), action: z.literal("open") }),
  z.strictObject({
    status: z.literal("succeeded"),
    action: projectFileAction,
    fileName: z.string(),
    sourceRevision: revision,
    backupName: z.string(),
  }),
  z.strictObject({
    status: z.literal("failed"),
    action: projectFileAction,
    message: z.string(),
    rollback: z.enum(["restored", "unverified"]),
  }),
]);

export const bridgeSnapshotSchema = z.strictObject({
  protocolVersion: z.literal(PROTOCOL_VERSION),
  projectId: bridgeProjectIdSchema,
  revision,
  playing: z.boolean(),
  outputGain: normalizedValue,
  sample: z
    .strictObject({
      name: z.string(),
      assetId: z
        .string()
        .regex(/^[a-f0-9]{64}$/)
        .optional(),
      duration: z.number().nonnegative(),
      waveform: z.array(z.number().min(-1).max(1)).max(256),
      originalFrames: z
        .number()
        .int()
        .positive()
        .max(48000 * 120)
        .optional(),
      edits: sampleEditsSchema.optional(),
    })
    .nullable(),
  plugin: z
    .strictObject({
      name: z.string(),
      manufacturer: z.string(),
      version: z.string(),
      bypassed: z.boolean(),
      parameters: z.array(pluginParameterSchema),
    })
    .nullable(),
  mixer: mixerSnapshotSchema.optional(),
  assetMetadata: z.array(projectAssetMetadataSchema).max(1024).optional(),
  preparingSample: z.boolean().optional(),
  locks: intentLocksSchema.optional(),
  branch: branchSnapshotSchema.nullable().optional(),
  recoveryRequired: z.boolean().optional(),
  sequence: sequenceSnapshotSchema.optional(),
  sequenceStep: z.number().int().min(0).max(127).optional(),
  projectFilesStatus: projectFilesStatusSchema.nullable().optional(),
  projectFilesKind: z.enum(["backup", "document-v2"]).optional(),
  canUndo: z.boolean(),
  canRedo: z.boolean(),
  exportStatus: exportStatusSchema.nullable().optional(),
  pluginHostError: z.string().optional(),
  audioDevice: z.string(),
  lastError: z.string(),
});

export const commandResultSchema = z.discriminatedUnion("status", [
  z.strictObject({
    commandId: identifier,
    status: z.literal("applied"),
    revision,
  }),
  z.strictObject({
    commandId: identifier,
    status: z.literal("pending"),
    revision,
  }),
  z.strictObject({
    commandId: identifier,
    status: z.literal("failed"),
    revision,
    code: z.string(),
    message: z.string(),
    rollback: z.enum(["restored", "unverified"]).optional(),
  }),
]);

export type BridgeCommand = z.infer<typeof bridgeCommandSchema>;
export type CommandOperation = z.infer<typeof commandOperationSchema>;
export type BridgeSnapshot = z.infer<typeof bridgeSnapshotSchema>;
export type CommandResult = z.infer<typeof commandResultSchema>;

export type { MixerSnapshot, MixerTrack } from "./mixer-protocol";

export type { BranchSnapshot } from "./branch-protocol";
