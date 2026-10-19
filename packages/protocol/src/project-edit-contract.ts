import { z } from "zod";
import {
  PROJECT_LENGTH_TICKS,
  lockTargetSchema,
  normalizedValueSchema,
  patternSchema,
  projectDocumentSchema,
  projectIdSchema,
  projectRevisionSchema,
  sampleRegionSchema,
  type LockTarget,
  type ProjectDocument,
} from "./project-document";

export const projectEditSchema = z.strictObject({
  format: z.literal("ayotbi.edit"),
  schemaVersion: z.literal(1),
  commandId: projectIdSchema,
  projectId: projectIdSchema,
  expectedRevision: projectRevisionSchema,
  source: z.enum(["direct", "ai", "candidate"]),
  operations: z
    .array(
      z.discriminatedUnion("type", [
        z.strictObject({
          type: z.literal("project.setTempo"),
          tempoBpm: z.number().min(20).max(300),
        }),
        z.strictObject({
          type: z.literal("track.setMix"),
          trackId: projectIdSchema,
          gain: normalizedValueSchema,
          pan: z.number().min(-1).max(1),
          muted: z.boolean(),
          solo: z.boolean(),
        }),
        z.strictObject({
          type: z.literal("pad.setSample"),
          padId: projectIdSchema,
          region: sampleRegionSchema,
        }),
        z.strictObject({
          type: z.literal("pad.setPattern"),
          padId: projectIdSchema,
          pattern: patternSchema,
        }),
        z.strictObject({
          type: z.literal("clip.setRegion"),
          clipId: projectIdSchema,
          region: sampleRegionSchema,
        }),
        z.strictObject({
          type: z.literal("clip.setPlacement"),
          clipId: projectIdSchema,
          startTick: z.number().int().nonnegative(),
          lengthTicks: z.number().int().positive(),
        }),
        z.strictObject({
          type: z.literal("plugin.setParameter"),
          instanceId: projectIdSchema,
          parameterId: projectIdSchema,
          value: normalizedValueSchema,
        }),
        z.strictObject({
          type: z.literal("plugin.setBypass"),
          instanceId: projectIdSchema,
          bypassed: z.boolean(),
        }),
        z.strictObject({
          type: z.literal("lock.set"),
          target: lockTargetSchema,
          locked: z.boolean(),
        }),
      ]),
    )
    .min(1)
    .max(128),
});

export type ProjectEdit = z.infer<typeof projectEditSchema>;
type ProjectOperation = ProjectEdit["operations"][number];
type EditRejectionCode =
  | "INVALID_DOCUMENT"
  | "INVALID_COMMAND"
  | "PROJECT_MISMATCH"
  | "REVISION_CONFLICT"
  | "REVISION_EXHAUSTED"
  | "TARGET_NOT_FOUND"
  | "INVALID_RANGE"
  | "LOCKED"
  | "EXPLICIT_LOCK_CHANGE_REQUIRED";
export type ProjectEditValidation =
  | { ok: true; command: ProjectEdit }
  | { ok: false; code: EditRejectionCode; operationIndex?: number };

function hasTarget(document: ProjectDocument, target: LockTarget) {
  const entries = {
    track: document.tracks,
    pad: document.pads,
    clip: document.clips,
  };
  return entries[target.type].some((entry) => entry.id === target.id);
}

function getAffectedTargets(
  document: ProjectDocument,
  operation: ProjectOperation,
): LockTarget[] | null {
  const trackTargets = (trackId: string): LockTarget[] => [
    { type: "track", id: trackId },
    ...document.pads
      .filter((pad) => pad.trackId === trackId)
      .map((pad) => ({ type: "pad" as const, id: pad.id })),
    ...document.clips
      .filter((clip) => clip.trackId === trackId)
      .map((clip) => ({ type: "clip" as const, id: clip.id })),
  ];
  switch (operation.type) {
    case "project.setTempo":
      return document.tracks.flatMap((track) => trackTargets(track.id));
    case "track.setMix": {
      const track = document.tracks.find(
        (entry) => entry.id === operation.trackId,
      );
      if (!track) return null;
      // 솔로는 다른 트랙의 가청 상태도 바꾸므로 프로젝트 전체 잠금을 검사한다.
      return track.solo !== operation.solo
        ? document.tracks.flatMap((entry) => trackTargets(entry.id))
        : trackTargets(track.id);
    }
    case "pad.setSample":
    case "pad.setPattern": {
      const pad = document.pads.find((entry) => entry.id === operation.padId);
      return pad
        ? [
            { type: "pad", id: pad.id },
            { type: "track", id: pad.trackId },
          ]
        : null;
    }
    case "clip.setRegion":
    case "clip.setPlacement": {
      const clip = document.clips.find(
        (entry) => entry.id === operation.clipId,
      );
      return clip
        ? [
            { type: "clip", id: clip.id },
            { type: "track", id: clip.trackId },
          ]
        : null;
    }
    case "plugin.setParameter":
    case "plugin.setBypass": {
      const track = document.tracks.find(
        (entry) => entry.pluginInstanceId === operation.instanceId,
      );
      return track ? trackTargets(track.id) : null;
    }
    case "lock.set":
      return hasTarget(document, operation.target) ? [operation.target] : null;
  }
}

function validateOperationRange(
  document: ProjectDocument,
  operation: ProjectOperation,
): EditRejectionCode | null {
  if ("region" in operation) {
    const asset = document.assets.find(
      (entry) => entry.id === operation.region.assetId,
    );
    if (!asset) return "TARGET_NOT_FOUND";
    if (operation.region.endFrame > asset.frameCount) return "INVALID_RANGE";
  }
  if (
    operation.type === "clip.setPlacement" &&
    operation.startTick + operation.lengthTicks > PROJECT_LENGTH_TICKS
  )
    return "INVALID_RANGE";
  if (operation.type === "plugin.setParameter") {
    const plugin = document.plugins.find(
      (entry) => entry.id === operation.instanceId,
    );
    if (!plugin?.parameters.some((entry) => entry.id === operation.parameterId))
      return "TARGET_NOT_FOUND";
  }
  return null;
}

// 계약의 사전 검사만 수행한다. 자원 준비·오디오 적용·롤백은 실행 계층의 책임이다.
export function validateProjectEdit({
  document: documentInput,
  command: commandInput,
}: {
  document: unknown;
  command: unknown;
}): ProjectEditValidation {
  const documentResult = projectDocumentSchema.safeParse(documentInput);
  if (!documentResult.success) return { ok: false, code: "INVALID_DOCUMENT" };
  const commandResult = projectEditSchema.safeParse(commandInput);
  if (!commandResult.success) return { ok: false, code: "INVALID_COMMAND" };
  const document = documentResult.data;
  const command = commandResult.data;
  if (command.projectId !== document.id)
    return { ok: false, code: "PROJECT_MISMATCH" };
  if (command.expectedRevision !== document.revision)
    return { ok: false, code: "REVISION_CONFLICT" };
  if (document.revision === Number.MAX_SAFE_INTEGER)
    return { ok: false, code: "REVISION_EXHAUSTED" };
  const hasLockChange = command.operations.some(
    (operation) => operation.type === "lock.set",
  );
  if (
    hasLockChange &&
    (command.source !== "direct" || command.operations.length !== 1)
  )
    return { ok: false, code: "EXPLICIT_LOCK_CHANGE_REQUIRED" };
  for (const [operationIndex, operation] of command.operations.entries()) {
    const affected = getAffectedTargets(document, operation);
    if (!affected)
      return { ok: false, code: "TARGET_NOT_FOUND", operationIndex };
    const rangeError = validateOperationRange(document, operation);
    if (rangeError) return { ok: false, code: rangeError, operationIndex };
    if (
      operation.type !== "lock.set" &&
      document.locks.some((lock) =>
        affected.some(
          (target) => target.type === lock.type && target.id === lock.id,
        ),
      )
    )
      return { ok: false, code: "LOCKED", operationIndex };
  }
  return { ok: true, command };
}
