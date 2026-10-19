import { describe, expect, test } from "vitest";
import fixture from "./fixtures/project-v1.json";
import { projectDocumentSchema } from "./project-document";
import { projectEditResultSchema } from "./project-edit-result";
import {
  projectHistoryCommandSchema,
  projectHistorySchema,
} from "./project-history";

describe("MVP 프로젝트 문서 계약", () => {
  test("고정한 버전의 메타데이터를 JSON으로 왕복한다", () => {
    const document = projectDocumentSchema.parse(fixture);
    expect(
      projectDocumentSchema.parse(JSON.parse(JSON.stringify(document))),
    ).toEqual(document);
  });

  test.each([
    { schemaVersion: 2 },
    { storageVersion: 1 },
    { localPath: "/private/project" },
    { revision: Number.MAX_SAFE_INTEGER + 1 },
    { sampleRate: 44100 },
    { lengthBars: 16 },
    { tempoBpm: Infinity },
    { tempoBpm: 0 },
    { id: "../outside" },
  ])("지원하지 않는 문서·버전·경로를 거절한다: %j", (change) => {
    const original = JSON.stringify(fixture);
    expect(
      projectDocumentSchema.safeParse({ ...fixture, ...change }).success,
    ).toBe(false);
    expect(JSON.stringify(fixture)).toBe(original);
  });

  test.each([
    "missingAsset",
    "rangeOverflow",
    "emptyRange",
    "fadeOverflow",
    "duplicateId",
    "duplicateSlot",
    "duplicateStep",
    "wrongTrackKind",
    "duplicateSampler",
    "unknownPlugin",
    "sharedPlugin",
    "duplicateParameter",
    "badHash",
    "absoluteBlobPath",
    "clipOverflow",
    "missingLockTarget",
    "duplicateLock",
  ])("문서 안의 잘못된 참조를 거절한다: %s", (scenario) => {
    const document = structuredClone(fixture);
    const pad = document.pads[0]!;
    const asset = document.assets[0]!;
    const plugin = document.plugins[0]!;
    switch (scenario) {
      case "missingAsset":
        pad.region.assetId = "missing";
        break;
      case "rangeOverflow":
        pad.region.endFrame = 48001;
        break;
      case "emptyRange":
        pad.region.endFrame = 0;
        break;
      case "fadeOverflow":
        pad.region.fadeInFrames = 48001;
        break;
      case "duplicateId":
        document.assets.push(asset);
        break;
      case "duplicateSlot":
        document.pads.push({ ...pad, id: "other-pad" });
        break;
      case "duplicateStep":
        pad.pattern.push(pad.pattern[0]!);
        break;
      case "wrongTrackKind":
        pad.trackId = "track-audio";
        break;
      case "duplicateSampler":
        document.tracks[1]!.kind = "sampler";
        break;
      case "unknownPlugin":
        document.tracks[0]!.pluginInstanceId = "missing";
        break;
      case "sharedPlugin":
        document.tracks[1]!.pluginInstanceId = plugin.id;
        break;
      case "duplicateParameter":
        plugin.parameters.push(plugin.parameters[0]!);
        break;
      case "badHash":
        asset.content.sha256 = "not-a-hash";
        break;
      case "absoluteBlobPath":
        Object.assign(asset.content, { path: "/private/audio.wav" });
        break;
      case "clipOverflow":
        document.clips[0]!.startTick = 30720;
        break;
      case "missingLockTarget":
        Object.assign(document, { locks: [{ type: "pad", id: "missing" }] });
        break;
      case "duplicateLock":
        Object.assign(document, {
          locks: [
            { type: "pad", id: pad.id },
            { type: "pad", id: pad.id },
          ],
        });
        break;
    }
    expect(projectDocumentSchema.safeParse(document).success).toBe(false);
  });

  test("미지원 아키텍처의 플러그인 상태도 문서에서 보존한다", () => {
    const document = structuredClone(fixture);
    document.plugins[0]!.architecture = "x86_64";
    expect(projectDocumentSchema.parse(document).plugins[0]?.state).toEqual(
      fixture.plugins[0]?.state,
    );
  });
});

describe("명령 결과와 Undo 계약", () => {
  const identity = {
    format: "ayotbi.edit-result",
    schemaVersion: 1,
    projectId: "fixture-project",
    commandId: "edit-1",
  };
  test.each([
    { status: "pending", acceptedRevision: 7 },
    { status: "applied", previousRevision: 7, revision: 8 },
    { status: "rejected", code: "LOCKED", revision: 7 },
    {
      status: "failed",
      code: "APPLY_FAILED",
      rollback: "restored",
      lastKnownRevision: 7,
    },
    {
      status: "failed",
      code: "SAVE_FAILED",
      rollback: "unverified",
      lastKnownRevision: 7,
    },
  ])("처리 중·적용·거절·복구 실패를 구분한다: %j", (result) => {
    expect(
      projectEditResultSchema.safeParse({ ...identity, ...result }).success,
    ).toBe(true);
  });
  test("적용 응답은 리비전을 정확히 한 번 증가시킨다", () => {
    expect(
      projectEditResultSchema.safeParse({
        ...identity,
        status: "applied",
        previousRevision: 7,
        revision: 9,
      }).success,
    ).toBe(false);
    expect(
      projectEditResultSchema.safeParse({
        ...identity,
        status: "failed",
        code: "APPLY_FAILED",
        lastKnownRevision: 7,
      }).success,
    ).toBe(false);
  });

  const first = { sha256: "a".repeat(64), byteLength: 128 };
  const second = { sha256: "b".repeat(64), byteLength: 256 };
  const third = { sha256: "c".repeat(64), byteLength: 512 };
  const history = {
    format: "ayotbi.history",
    schemaVersion: 1,
    projectId: "fixture-project",
    documentRevision: 10,
    cursor: 1,
    entries: [
      { commandId: "edit-1", beforeCheckpoint: first, afterCheckpoint: second },
      { commandId: "edit-2", beforeCheckpoint: second, afterCheckpoint: third },
    ],
  };
  test("문서·플러그인 상태를 포함할 체크포인트와 Undo·Redo 커서를 보존한다", () => {
    expect(projectHistorySchema.parse(history)).toEqual(history);
    expect(
      projectHistoryCommandSchema.parse({
        format: "ayotbi.history-command",
        schemaVersion: 1,
        commandId: "undo-1",
        projectId: history.projectId,
        expectedRevision: 10,
        operation: "undo",
      }).operation,
    ).toBe("undo");
  });
  test.each([
    { cursor: 3 },
    { entries: [history.entries[0], history.entries[0]] },
    {
      entries: [
        history.entries[0],
        { ...history.entries[1], beforeCheckpoint: first },
      ],
    },
    {
      entries: [
        history.entries[0],
        {
          ...history.entries[1],
          beforeCheckpoint: { ...second, byteLength: 1 },
        },
      ],
    },
  ])("잘못된 커서·중복 명령·끊어진 체크포인트를 거절한다: %j", (change) => {
    expect(
      projectHistorySchema.safeParse({ ...history, ...change }).success,
    ).toBe(false);
  });
});
