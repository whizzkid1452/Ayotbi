import { z } from "zod";

export const PROJECT_SCHEMA_VERSION = 1;
export const TICKS_PER_BEAT = 960;
export const PROJECT_LENGTH_TICKS = 8 * 4 * TICKS_PER_BEAT;

export const projectIdSchema = z
  .string()
  .regex(/^[a-zA-Z0-9][a-zA-Z0-9_-]{0,127}$/);
export const projectRevisionSchema = z.number().int().nonnegative().safe();
export const normalizedValueSchema = z.number().min(0).max(1);
const frameSchema = z.number().int().nonnegative().safe();

export const blobReferenceSchema = z.strictObject({
  sha256: z.string().regex(/^[a-f0-9]{64}$/),
  byteLength: z.number().int().positive().safe(),
});

export const sampleRegionSchema = z
  .strictObject({
    assetId: projectIdSchema,
    startFrame: frameSchema,
    endFrame: frameSchema,
    gain: normalizedValueSchema,
    reverse: z.boolean(),
    pitchSemitones: z.number().min(-24).max(24),
    fadeInFrames: frameSchema,
    fadeOutFrames: frameSchema,
  })
  .superRefine((region, context) => {
    if (region.endFrame <= region.startFrame)
      context.addIssue({ code: "custom", message: "빈 샘플 범위" });
    if (
      region.fadeInFrames + region.fadeOutFrames >
      region.endFrame - region.startFrame
    )
      context.addIssue({
        code: "custom",
        message: "페이드가 샘플 범위를 초과",
      });
  });

export const patternSchema = z
  .array(
    z.strictObject({
      step: z.number().int().min(0).max(127),
      velocity: normalizedValueSchema,
    }),
  )
  .max(128)
  .refine(
    (notes) => new Set(notes.map((note) => note.step)).size === notes.length,
    "같은 패드의 스텝 중복",
  );

export const lockTargetSchema = z.strictObject({
  type: z.enum(["track", "pad", "clip"]),
  id: projectIdSchema,
});

const trackSchema = z.strictObject({
  id: projectIdSchema,
  kind: z.enum(["sampler", "audio"]),
  name: z.string().min(1).max(128),
  gain: normalizedValueSchema,
  pan: z.number().min(-1).max(1),
  muted: z.boolean(),
  solo: z.boolean(),
  pluginInstanceId: projectIdSchema.nullable(),
});

export const pluginInstanceSchema = z.strictObject({
  id: projectIdSchema,
  format: z.literal("vst3"),
  pluginId: z.string().min(1).max(256),
  vendor: z.string().min(1).max(256),
  version: z.string().min(1).max(128),
  architecture: z.enum(["arm64", "x86_64", "universal"]),
  bypassed: z.boolean(),
  state: blobReferenceSchema,
  parameters: z
    .array(
      z.strictObject({
        id: projectIdSchema,
        value: normalizedValueSchema,
      }),
    )
    .max(65536)
    .refine(
      (parameters) =>
        new Set(parameters.map((parameter) => parameter.id)).size ===
        parameters.length,
      "플러그인 파라미터 ID 중복",
    ),
});

export const projectDocumentSchema = z
  .strictObject({
    format: z.literal("ayotbi.project"),
    schemaVersion: z.literal(PROJECT_SCHEMA_VERSION),
    id: projectIdSchema,
    revision: projectRevisionSchema,
    sampleRate: z.literal(48000),
    timeSignature: z.literal("4/4"),
    ticksPerBeat: z.literal(TICKS_PER_BEAT),
    lengthBars: z.literal(8),
    tempoBpm: z.number().min(20).max(300),
    assets: z
      .array(
        z.strictObject({
          id: projectIdSchema,
          name: z.string().min(1).max(256),
          content: blobReferenceSchema,
          format: z.literal("wav"),
          sampleRate: z.literal(48000),
          channels: z.union([z.literal(1), z.literal(2)]),
          frameCount: z.number().int().positive().safe(),
          sourceBpm: z.number().min(20).max(300).nullable(),
          rights: z.strictObject({
            basis: z.enum(["generated", "user-provided", "licensed"]),
            reference: z.string().min(1).max(1024),
          }),
        }),
      )
      .max(1024),
    tracks: z.array(trackSchema).max(8),
    pads: z
      .array(
        z.strictObject({
          id: projectIdSchema,
          trackId: projectIdSchema,
          slot: z.number().int().min(0).max(15),
          region: sampleRegionSchema,
          pattern: patternSchema,
        }),
      )
      .max(16),
    clips: z
      .array(
        z.strictObject({
          id: projectIdSchema,
          trackId: projectIdSchema,
          startTick: z.number().int().nonnegative().max(PROJECT_LENGTH_TICKS),
          lengthTicks: z.number().int().positive().max(PROJECT_LENGTH_TICKS),
          region: sampleRegionSchema,
        }),
      )
      .max(4096),
    plugins: z.array(pluginInstanceSchema).max(4),
    locks: z.array(lockTargetSchema).max(4120),
  })
  .superRefine((document, context) => {
    const issue = (message: string, path: PropertyKey[] = []) =>
      context.addIssue({ code: "custom", message, path });
    for (const key of [
      "assets",
      "tracks",
      "pads",
      "clips",
      "plugins",
    ] as const) {
      const ids = document[key].map((entry) => entry.id);
      if (new Set(ids).size !== ids.length) issue("ID 중복", [key]);
    }
    if (document.tracks.filter((track) => track.kind === "sampler").length > 1)
      issue("샘플러 트랙은 하나까지 허용", ["tracks"]);
    if (document.tracks.filter((track) => track.kind === "audio").length > 7)
      issue("오디오 트랙은 일곱 개까지 허용", ["tracks"]);
    const assets = new Map(document.assets.map((asset) => [asset.id, asset]));
    const tracks = new Map(document.tracks.map((track) => [track.id, track]));
    const plugins = new Set(document.plugins.map((plugin) => plugin.id));
    const assignedPlugins = new Set<string>();
    document.tracks.forEach((track, index) => {
      if (!track.pluginInstanceId) return;
      if (
        !plugins.has(track.pluginInstanceId) ||
        assignedPlugins.has(track.pluginInstanceId)
      )
        issue("플러그인 참조 누락 또는 인스턴스 공유", ["tracks", index]);
      assignedPlugins.add(track.pluginInstanceId);
    });
    if (assignedPlugins.size !== plugins.size)
      issue("트랙에 배치되지 않은 플러그인", ["plugins"]);
    const slots = new Set<number>();
    for (const key of ["pads", "clips"] as const) {
      document[key].forEach((entry, index) => {
        const path = [key, index];
        const expectedKind = key === "pads" ? "sampler" : "audio";
        if (tracks.get(entry.trackId)?.kind !== expectedKind)
          issue("트랙 참조 또는 종류 불일치", path);
        const asset = assets.get(entry.region.assetId);
        if (!asset || entry.region.endFrame > asset.frameCount)
          issue("자산 참조 누락 또는 범위 초과", path);
      });
    }
    document.pads.forEach((pad, index) => {
      if (slots.has(pad.slot)) issue("패드 슬롯 중복", ["pads", index]);
      slots.add(pad.slot);
    });
    document.clips.forEach((clip, index) => {
      if (clip.startTick + clip.lengthTicks > PROJECT_LENGTH_TICKS)
        issue("클립이 8마디 범위를 초과", ["clips", index]);
    });
    const lockKeys = new Set<string>();
    const targets = {
      track: tracks,
      pad: new Map(document.pads.map((pad) => [pad.id, pad])),
      clip: new Map(document.clips.map((clip) => [clip.id, clip])),
    };
    document.locks.forEach((lock, index) => {
      const key = `${lock.type}:${lock.id}`;
      if (!targets[lock.type].has(lock.id) || lockKeys.has(key))
        issue("잠금 대상 누락 또는 중복", ["locks", index]);
      lockKeys.add(key);
    });
  });

export type ProjectDocument = z.infer<typeof projectDocumentSchema>;
export type LockTarget = z.infer<typeof lockTargetSchema>;
