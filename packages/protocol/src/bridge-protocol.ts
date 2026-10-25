import { z } from "zod";

export const PROTOCOL_VERSION = 2;
export const BRIDGE_URL = "http://127.0.0.1:45821";
const revision = z.number().int().min(0).max(Number.MAX_SAFE_INTEGER);
const identifier = z.string().min(1).max(128);
const normalizedValue = z.number().min(0).max(1);

export const commandOperationSchema = z.discriminatedUnion("type", [
  z.strictObject({ type: z.literal("transport.play") }),
  z.strictObject({ type: z.literal("transport.stop") }),
  z.strictObject({ type: z.literal("output.setGain"), value: normalizedValue }),
  z.strictObject({ type: z.literal("sample.choose") }),
  z.strictObject({
    type: z.literal("sample.useAsset"),
    assetId: z.string().regex(/^[a-f0-9]{64}$/),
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
]);

export const bridgeCommandSchema = z.strictObject({
  protocolVersion: z.literal(PROTOCOL_VERSION),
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

export const bridgeSnapshotSchema = z.strictObject({
  protocolVersion: z.literal(PROTOCOL_VERSION),
  projectId: identifier,
  revision,
  playing: z.boolean(),
  outputGain: normalizedValue,
  sample: z
    .strictObject({
      name: z.string(),
      duration: z.number().nonnegative(),
      waveform: z.array(z.number().min(-1).max(1)).max(256),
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
  canUndo: z.boolean(),
  canRedo: z.boolean(),
  exportStatus: exportStatusSchema.nullable().optional(),
  audioDevice: z.string(),
  lastError: z.string(),
});

export const commandResultSchema = z.strictObject({
  commandId: identifier,
  status: z.literal("applied"),
  revision,
});

export type BridgeCommand = z.infer<typeof bridgeCommandSchema>;
export type CommandOperation = z.infer<typeof commandOperationSchema>;
export type BridgeSnapshot = z.infer<typeof bridgeSnapshotSchema>;
export type CommandResult = z.infer<typeof commandResultSchema>;
