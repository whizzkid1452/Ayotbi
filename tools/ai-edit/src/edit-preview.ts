import { randomUUID } from "node:crypto";
import { z } from "zod";

import { ControlError, type ControlCall } from "./control-client.js";
import { intentSchema, type EditOperation, type InterpretEdit } from "./edit-intent.js";

const decimal = z.string().regex(/^\d+$/);

export const approvalSchema = z.object({
  generation: z.string(),
  baseRevision: decimal,
  commandVersion: z.number().int(),
  requestId: z.uuid(),
  commands: z.array(z.union([
    z.object({ name: z.literal("track.set_gain"), args: z.object({ trackId: z.string(), gainDb: z.number() }).strict() }),
    z.object({ name: z.literal("track.set_mute"), args: z.object({ trackId: z.string(), muted: z.boolean() }).strict() }),
    z.object({ name: z.literal("track.set_solo"), args: z.object({ trackId: z.string(), solo: z.boolean() }).strict() }),
    z.object({ name: z.literal("audio.set_gain"), args: z.object({ clipId: z.string(), gainDb: z.number() }).strict() }),
  ])).min(1).max(8),
});

export const snapshotSchema = z.object({
  projectId: z.string(),
  generation: z.string(),
  revision: decimal,
  commandVersion: z.number().int(),
  selectedTrackId: z.string(),
  selectedClipIds: z.array(z.string()),
});

export const choiceSchema = z.object({
  snapshot: snapshotSchema,
  intent: intentSchema,
  selected: z.record(z.string(), z.string()),
});

const trackSchema = z.object({
  name: z.string(),
  gainDb: z.number(),
  muted: z.boolean(),
  solo: z.boolean(),
});

const clipSchema = z.object({
  trackId: z.string(),
  gainDb: z.number(),
  positionTicks: decimal,
});

const previewSchema = z.object({
  ok: z.literal(true),
  changesTruncated: z.boolean(),
  changes: z.array(z.object({
    path: z.string(),
    before: z.record(z.string(), z.unknown()),
    after: z.record(z.string(), z.unknown()),
  })),
});

export type Snapshot = z.infer<typeof snapshotSchema>;
type Choice = z.infer<typeof choiceSchema>;
export type Field = "gainDb" | "muted" | "solo";
type Value = number | boolean;
export type Target = { id: string; name: string; label: string; values: Partial<Record<Field, Value>>; path: string };
type Change = { label: string; field: Field; before: Value; after: Value };
type Reading = { label: string; values: Partial<Record<Field, Value>> };

export type Review =
  | { kind: "clarify" | "unsupported"; message: string }
  | { kind: "choice"; message: string; operationIndex: number; options: Array<{ id: string; label: string }>; choice: Choice }
  | { kind: "reading"; values: Reading[] }
  | { kind: "preview"; changes: Change[]; approval: z.infer<typeof approvalSchema> };

export function verifySnapshot(expected: Snapshot, current: Snapshot) {
  if (expected.projectId !== current.projectId || expected.generation !== current.generation ||
      expected.revision !== current.revision || expected.commandVersion !== current.commandVersion) {
    throw new ControlError("stale_revision", "곡이 변경됐습니다. 현재 상태에서 다시 요청해주세요.");
  }
}

const normalize = (value: string) => value.normalize("NFKC").trim().toLowerCase();
const escapePath = (value: string) => value.replaceAll("~", "~0").replaceAll("/", "~1");

async function readTargets({ call, snapshot, includeClips }: {
  call: ControlCall;
  snapshot: Snapshot;
  includeClips: boolean;
}) {
  const trackContext = snapshotSchema.extend({
    data: z.record(z.string(), trackSchema),
  }).parse(await call("context.get", { section: "tracks" }));
  verifySnapshot(snapshot, trackContext);

  const clips = includeClips ? snapshotSchema.extend({ data: z.record(z.string(), clipSchema) })
    .parse(await call("context.get", { section: "audioClips" })) : undefined;
  if (clips) verifySnapshot(snapshot, clips);
  return toTargets(trackContext.data, clips?.data ?? {});
}

function toTargets(trackData: Record<string, z.infer<typeof trackSchema>>, clipData: Record<string, z.infer<typeof clipSchema>>) {
  const tracks = Object.entries(trackData).map(([id, track]): Target => ({
    id, name: track.name, label: track.name, path: "tracks/" + escapePath(id),
    values: { gainDb: track.gainDb, muted: track.muted, solo: track.solo },
  }));
  const clips = Object.entries(clipData).map(([id, clip]): Target => {
    const name = trackData[clip.trackId]?.name ?? clip.trackId;
    return {
      id, name, label: `${name} · ${clip.positionTicks}틱의 오디오 클립`,
      path: "audioClips/" + escapePath(id), values: { gainDb: clip.gainDb },
    };
  });
  return { tracks, clips };
}

export const assistantContextSchema = snapshotSchema.extend({
  data: z.object({ tracks: z.record(z.string(), trackSchema), audioClips: z.record(z.string(), clipSchema) }),
}).transform(({ data, ...snapshot }) => ({ snapshot, ...toTargets(data.tracks, data.audioClips) }));

export async function readAssistantContext(call: ControlCall) {
  return assistantContextSchema.parse(await call("context.get", { section: "assistant" }));
}

export type AssistantContext = z.infer<typeof assistantContextSchema>;

export function matchTargets({ operation, snapshot, targets }: {
  operation: EditOperation;
  snapshot: Snapshot;
  targets: Target[];
}) {
  if (operation.reference === "selected") {
    const ids = operation.target === "track" ? [snapshot.selectedTrackId] : snapshot.selectedClipIds;
    return targets.filter((target) => ids.includes(target.id));
  }

  const name = normalize(operation.name ?? "");
  const exact = targets.filter((target) => normalize(target.name) === name);
  return exact.length ? exact : targets.filter((target) => normalize(target.name).includes(name));
}

function formatTarget({ target, duplicate }: { target: Target; duplicate: boolean }) {
  return duplicate ? `${target.label} (${target.id})` : target.label;
}

export async function inspectEdit({ call, interpret, text }: {
  call: ControlCall;
  interpret: InterpretEdit;
  text: string;
}): Promise<Review> {
  const snapshot = snapshotSchema.parse(await call("context.get", { section: "summary" }));
  const intent = intentSchema.parse(await interpret(text));
  return previewIntent({ call, choice: { snapshot, intent, selected: {} } });
}

export async function previewIntent({ call, choice }: { call: ControlCall; choice: Choice }): Promise<Review> {
  const { snapshot, intent, selected } = choice;
  if (intent.kind !== "operations") return { kind: intent.kind, message: intent.message };

  const { tracks, clips } = await readTargets({
    call, snapshot, includeClips: intent.operations.some((operation) => operation.target === "audio_clip"),
  });
  const resolved: Array<{ operation: EditOperation; target: Target }> = [];

  for (const [index, operation] of intent.operations.entries()) {
    const targets = operation.target === "track" ? tracks : clips;
    const matches = matchTargets({ operation, snapshot, targets });
    const selection = selected[String(index)];
    if (!matches.length)
      return { kind: "clarify", message: operation.target === "track"
        ? "대상 트랙을 찾지 못했습니다. 트랙을 선택하거나 정확한 이름을 알려주세요."
        : "대상 오디오 클립을 찾지 못했습니다. 오디오 클립을 선택해주세요." };

    if (!selection && matches.length > 1) {
      const options = matches.map((target) => ({
        id: target.id,
        label: formatTarget({ target, duplicate: matches.some((other) => other.id !== target.id && other.label === target.label) }),
      }));
      return { kind: "choice", message: "어느 항목을 말씀하셨나요?", operationIndex: index, options, choice };
    }

    const target = selection ? matches.find(({ id }) => id === selection) : matches[0];
    if (!target) throw new ControlError("invalid_target", "제시된 대상 중에서 선택해주세요.");
    resolved.push({ operation, target });
  }

  if (resolved.every(({ operation }) => operation.action === "read")) {
    return { kind: "reading", values: resolved.map(({ target }) => ({ label: target.label, values: target.values })) };
  }

  return previewResolved({ call, snapshot, tracks, clips, resolved });
}

export async function previewResolved({ call, snapshot, tracks, clips, resolved }: AssistantContext & {
  call: ControlCall; resolved: Array<{ operation: EditOperation; target: Target }>;
}): Promise<Review> {
  const edits = resolved.map(({ operation, target }) => {
    if (operation.action === "set_mute" || operation.action === "set_solo") {
      const field = operation.action === "set_mute" ? "muted" : "solo";
      return { target, field, command: { name: "track." + operation.action, args: { trackId: target.id, [field]: operation.value } } } as const;
    }

    const currentGainDb = z.number().parse(target.values.gainDb);
    const requestedGainDb = z.number().parse(operation.value);
    const gainDb = operation.action === "adjust_gain" ? currentGainDb + requestedGainDb : requestedGainDb;
    const command = operation.target === "track"
      ? { name: "track.set_gain", args: { trackId: target.id, gainDb } }
      : { name: "audio.set_gain", args: { clipId: target.id, gainDb } };
    return { target, field: "gainDb", command } as const;
  });

  if (new Set(edits.map(({ target, field }) => target.path + "/" + field)).size !== edits.length)
    return { kind: "clarify", message: "한 대상의 같은 값은 한 번만 지정해주세요." };

  const approval = approvalSchema.parse({
    generation: snapshot.generation,
    baseRevision: snapshot.revision,
    commandVersion: snapshot.commandVersion,
    requestId: randomUUID(),
    commands: edits.map(({ command }) => command),
  });
  const appPreview = previewSchema.parse(await call("edit.preview", { ...approval, prepare: false }));
  if (appPreview.changesTruncated)
    throw new ControlError("preview_truncated", "전체 변경을 표시할 수 없습니다. 요청을 나눠주세요.");

  const valueSchema = z.union([z.number(), z.boolean()]);
  const changes = edits.flatMap(({ target, field }) => {
    const change = appPreview.changes.find(({ path }) => path === target.path);
    if (!change) return [];

    const before = valueSchema.parse(change.before[field]);
    const after = valueSchema.parse(change.after[field]);
    if (before === after) return [];

    const targets = target.path.startsWith("tracks/") ? tracks : clips;
    const label = formatTarget({ target, duplicate: targets.some((other) => other.id !== target.id && other.label === target.label) });
    return [{ label, field, before, after }];
  });
  return { kind: "preview", changes, approval };
}

const fieldNames = { gainDb: "게인", muted: "음소거", solo: "솔로" };

export function formatValue(value: Value) {
  return typeof value === "boolean" ? (value ? "켜짐" : "꺼짐") : `${Number(value.toFixed(6))} dB`;
}

export function formatReview(review: Review): string {
  switch (review.kind) {
    case "clarify":
    case "unsupported":
    case "choice":
      return review.message;
    case "reading":
      return review.values.map(({ label, values }) => `${label} · ${Object.entries(values)
        .map(([field, value]) => `${fieldNames[field as Field]} ${formatValue(value)}`).join(", ")}`).join("\n");
    case "preview":
      return review.changes.length ? review.changes.map(({ label, field, before, after }) =>
        `${label} · ${fieldNames[field]} ${formatValue(before)} → ${formatValue(after)}`).join("\n") : "변경할 값이 없습니다.";
  }
}
