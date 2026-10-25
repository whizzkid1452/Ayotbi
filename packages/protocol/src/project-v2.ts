import { z } from "zod";
import {
  blobReferenceSchema,
  projectIdSchema,
  projectRevisionSchema,
} from "./project-document";
import { sampleEditsSchema } from "./sample-edits";
import { branchRecipeSchema } from "./branch-protocol";
import { intentLocksSchema } from "./intent-lock-protocol";

const hash = z.string().regex(/^[a-f0-9]{64}$/);
const gain = z.number().min(0).max(1);
export const assetMetadataSchema = z.strictObject({
  sourceBpm: z.number().min(20).max(300).nullable(),
  rights: z
    .strictObject({
      basis: z.enum(["unknown", "generated", "user-provided", "licensed"]),
      reference: z.string().max(1024),
    })
    .superRefine((rights, context) => {
      if (rights.basis !== "unknown" && rights.reference.trim().length === 0)
        context.addIssue({
          code: "custom",
          message: "선택한 권리 근거의 참조를 입력해 주세요.",
        });
    }),
});
export const assetMetadataOperationSchema = z.strictObject({
  type: z.literal("asset.setMetadata"),
  assetId: hash,
  metadata: assetMetadataSchema,
});
export const projectV2OperationSchemas = [
  z.strictObject({ type: z.literal("project.exportDocument") }),
  z.strictObject({ type: z.literal("project.importDocument") }),
  assetMetadataOperationSchema,
] as const;
export const projectAssetMetadataSchema = z.strictObject({
  assetId: hash,
  name: z.string().min(1).max(256),
  ...assetMetadataSchema.shape,
});
const asset = z.strictObject({
  id: hash,
  name: z
    .string()
    .min(1)
    .max(255)
    .refine(
      (name) =>
        !name.includes("/") && !name.includes("\\") && !/[\r\n]/.test(name),
    ),
  content: blobReferenceSchema,
  format: z.literal("wav"),
  sampleRate: z.literal(48000),
  channels: z.union([z.literal(1), z.literal(2)]),
  frameCount: z
    .number()
    .int()
    .min(1)
    .max(48000 * 120),
  ...assetMetadataSchema.shape,
});
const pad = z.strictObject({
  assetId: z.union([hash, z.literal("")]),
  steps: z.array(gain).length(128),
  edits: sampleEditsSchema.nullable(),
});
const clip = z
  .strictObject({
    clipId: projectIdSchema,
    assetId: hash,
    trackIndex: z.number().int().min(1).max(7),
    startTick: z.number().int().min(0).max(30719),
    lengthTicks: z.number().int().min(1).max(30720),
    edits: sampleEditsSchema.nullable(),
  })
  .refine((entry) => entry.startTick + entry.lengthTicks <= 30720);
const track = z.strictObject({
  gain,
  pan: z.number().min(-1).max(1),
  muted: z.boolean(),
  solo: z.boolean(),
  pluginInstanceId: projectIdSchema.nullable(),
});
export const projectV2StateSchema = z.strictObject({
  mode: z.enum(["preview", "pattern"]),
  preview: z
    .strictObject({ assetId: hash, edits: sampleEditsSchema.nullable() })
    .nullable(),
  tempoBpm: z.number().min(20).max(300),
  pads: z.array(pad).length(16),
  clips: z.array(clip).max(128),
  tracks: z.array(track).length(8),
  masterPluginInstanceId: projectIdSchema.nullable(),
  masterBypassed: z.boolean(),
  outputGain: gain,
  locks: intentLocksSchema,
});
export const projectV2PluginSchema = z.strictObject({
  id: projectIdSchema,
  format: z.literal("vst3"),
  identifierKind: z.literal("juce-vst3-uniqueId"),
  pluginId: z.string().regex(/^[a-f0-9]{1,8}$/),
  name: z.string().min(1).max(256),
  vendor: z.string().min(1).max(256),
  version: z.string().min(1).max(128),
  architecture: z.enum(["arm64", "x86_64"]),
  bypassed: z.boolean(),
  state: blobReferenceSchema,
  parameters: z
    .array(z.strictObject({ id: z.string().min(1).max(256), value: gain }))
    .max(65536)
    .refine(
      (entries) =>
        new Set(entries.map((entry) => entry.id)).size === entries.length,
    ),
});
export const candidateRecipeRecordSchema = z.strictObject({
  commandId: projectIdSchema,
  candidateId: z.enum(["a", "b", "c"]),
  recipe: branchRecipeSchema,
});
export const projectDocumentV2Schema = z
  .strictObject({
    format: z.literal("ayotbi.project"),
    schemaVersion: z.literal(2),
    id: projectIdSchema,
    revision: projectRevisionSchema,
    sampleRate: z.literal(48000),
    timeSignature: z.literal("4/4"),
    ticksPerBeat: z.literal(960),
    lengthBars: z.literal(8),
    assets: z.array(asset).max(1024),
    plugins: z.array(projectV2PluginSchema).max(4),
    state: projectV2StateSchema,
    candidateRecipes: z.array(candidateRecipeRecordSchema).max(4096),
  })
  .superRefine((document, context) => {
    const fail = (message: string) =>
      context.addIssue({ code: "custom", message });
    const assets = new Map(document.assets.map((entry) => [entry.id, entry]));
    const plugins = new Set(document.plugins.map((entry) => entry.id));
    if (
      assets.size !== document.assets.length ||
      plugins.size !== document.plugins.length
    )
      fail("ID 중복");
    const master = document.plugins.find(
      (entry) => entry.id === document.state.masterPluginInstanceId,
    );
    if (master && master.bypassed !== document.state.masterBypassed)
      fail("마스터 바이패스 참조 불일치");
    const slots = [
      ...document.state.tracks.map((entry) => entry.pluginInstanceId),
      document.state.masterPluginInstanceId,
    ].filter((entry) => entry !== null);
    if (
      new Set(slots).size !== slots.length ||
      slots.length !== plugins.size ||
      slots.some((id) => !plugins.has(id))
    )
      fail("플러그인 배치 참조 불일치");
    const region = (
      id: string,
      edits: z.infer<typeof sampleEditsSchema> | null,
    ) => {
      const entry = assets.get(id);
      if (!entry || (edits && edits.endFrame > entry.frameCount))
        fail("자산 참조 또는 프레임 범위 불일치");
    };
    if (document.state.preview)
      region(document.state.preview.assetId, document.state.preview.edits);
    document.state.pads.forEach((entry) => {
      if (entry.assetId) region(entry.assetId, entry.edits);
      else if (entry.edits || entry.steps.some((value) => value !== 0))
        fail("빈 패드에 소리 존재");
    });
    const clips = new Set(document.state.clips.map((entry) => entry.clipId));
    if (clips.size !== document.state.clips.length) fail("클립 ID 중복");
    document.state.clips.forEach((entry) => region(entry.assetId, entry.edits));
    document.state.locks.forEach((entry) => {
      if (entry.type === "clip" && !clips.has(entry.id)) fail("잠금 클립 누락");
    });
    if (
      new Set(document.candidateRecipes.map((entry) => entry.commandId))
        .size !== document.candidateRecipes.length
    )
      fail("후보 기록 중복");
  });
export const projectHistoryV2Schema = z
  .strictObject({
    format: z.literal("ayotbi.history"),
    schemaVersion: z.literal(2),
    projectId: projectIdSchema,
    documentRevision: projectRevisionSchema,
    cursor: z.number().int().min(0).max(128),
    entries: z
      .array(
        z.strictObject({
          commandId: projectIdSchema,
          origin: z.enum(["recorded", "migration-surrogate"]),
          beforeCheckpoint: blobReferenceSchema,
          afterCheckpoint: blobReferenceSchema,
        }),
      )
      .max(128),
  })
  .superRefine((history, context) => {
    const fail = () =>
      context.addIssue({
        code: "custom",
        message: "이력 연결 또는 커서 불일치",
      });
    if (
      history.cursor > history.entries.length ||
      new Set(history.entries.map((entry) => entry.commandId)).size !==
        history.entries.length
    )
      fail();
    history.entries.forEach((entry, index) => {
      const previous = history.entries[index - 1];
      if (
        previous &&
        (previous.afterCheckpoint.sha256 !== entry.beforeCheckpoint.sha256 ||
          previous.afterCheckpoint.byteLength !==
            entry.beforeCheckpoint.byteLength)
      )
        fail();
    });
  });
export type AssetMetadata = z.infer<typeof assetMetadataSchema>;
export type ProjectDocumentV2 = z.infer<typeof projectDocumentV2Schema>;
