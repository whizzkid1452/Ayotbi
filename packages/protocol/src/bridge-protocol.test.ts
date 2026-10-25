import { describe, expect, test } from "vitest";
import {
  bridgeCommandSchema,
  bridgeSnapshotSchema,
  exportStatusSchema,
  commandResultSchema,
  sampleEditsSchema,
} from "./bridge-protocol";

const command = {
  protocolVersion: 4,
  projectId: "bridge-aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
  commandId: "gain-1",
  expectedRevision: 3,
  operation: { type: "output.setGain", value: 0.25 },
};

describe("브리지 편집 계약", () => {
  test("대상 리비전과 명령 ID를 포함한 편집을 허용한다", () => {
    expect(bridgeCommandSchema.parse(command)).toEqual(command);
  });

  test.each([
    { protocolVersion: 1 },
    { protocolVersion: 2 },
    { protocolVersion: 3 },
    { projectId: undefined },
    { projectId: "other-project" },
    { projectId: "bridge-../private" },
    { expectedRevision: -1 },
    { expectedRevision: 1.1 },
    { expectedRevision: Number.MAX_SAFE_INTEGER + 1 },
    { commandId: "" },
    { operation: { type: "output.setGain", value: 1.1 } },
    { operation: { type: "output.setGain", value: NaN } },
    { operation: { type: "shell.execute", command: "arbitrary" } },
    { operation: { type: "sample.choose", path: "/private/file" } },
    { operation: { type: "sample.useAsset", assetId: "../private/file" } },
    {
      operation: {
        type: "sample.useAsset",
        assetId: "a".repeat(64),
        path: "/private/file",
      },
    },
    { operation: { type: "plugin.setParameter", index: -1, value: 0.5 } },
    { operation: { type: "plugin.setBypass", bypassed: "false" } },
    { unexpectedField: true },
  ])("잘못된 입력과 임의 파일·실행 권한을 거절한다: %j", (changes) => {
    expect(
      bridgeCommandSchema.safeParse({ ...command, ...changes }).success,
    ).toBe(false);
  });

  test.each(["project.exportDocument", "project.importDocument"])(
    "문서 v2 작업은 네이티브 선택기만 사용한다: %s",
    (type) => {
      expect(
        bridgeCommandSchema.safeParse({ ...command, operation: { type } })
          .success,
      ).toBe(true);
      expect(
        bridgeCommandSchema.safeParse({
          ...command,
          operation: { type, path: "/private/project.ayotbi2" },
        }).success,
      ).toBe(false);
    },
  );
  test("자산 권리 입력이 확인 완료 플래그나 파일 경로 권한을 추가할 수 없다", () => {
    const operation = {
      type: "asset.setMetadata",
      assetId: "a".repeat(64),
      metadata: {
        sourceBpm: null,
        rights: { basis: "unknown", reference: "" },
      },
    };
    expect(
      bridgeCommandSchema.safeParse({ ...command, operation }).success,
    ).toBe(true);
    expect(
      bridgeCommandSchema.safeParse({
        ...command,
        operation: {
          ...operation,
          metadata: { ...operation.metadata, approved: true },
        },
      }).success,
    ).toBe(false);
  });

  test("웹 스냅샷에는 로컬 경로와 플러그인 바이너리를 노출하지 않는다", () => {
    const snapshot = {
      protocolVersion: 4,
      projectId: "bridge-aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
      revision: 0,
      playing: false,
      outputGain: 0.2,
      sample: null,
      plugin: null,
      canUndo: false,
      canRedo: false,
      audioDevice: "",
      lastError: "",
    };
    expect(bridgeSnapshotSchema.parse(snapshot)).toEqual(snapshot);
    expect(
      bridgeSnapshotSchema.safeParse({ ...snapshot, localPath: "/Users/test" })
        .success,
    ).toBe(false);
  });
});

describe("WAV 내보내기 계약", () => {
  test("저장 경로는 네이티브 선택기로만 받는다", () => {
    expect(
      bridgeCommandSchema.safeParse({
        ...command,
        operation: { type: "project.exportWav" },
      }).success,
    ).toBe(true);
    expect(
      bridgeCommandSchema.safeParse({
        ...command,
        operation: { type: "project.exportWav", path: "/private/project.wav" },
      }).success,
    ).toBe(false);
  });
});

test("WAV 저장 결과는 유효한 프레임·피크·고정 리비전만 받는다", () => {
  const result = {
    status: "succeeded",
    sourceRevision: 5,
    fileName: "my-beat.wav",
    frames: 48000,
    peak: 0.8,
    clippedSamples: 0,
    tailTruncated: false,
  };
  expect(exportStatusSchema.parse(result)).toEqual(result);
  for (const changes of [
    { frames: 0 },
    { peak: Infinity },
    { clippedSamples: -1 },
    { sourceRevision: -1 },
    { localPath: "/private/export.wav" },
  ]) {
    expect(
      exportStatusSchema.safeParse({ ...result, ...changes }).success,
    ).toBe(false);
  }
});
describe("비파괴 샘플 편집 계약", () => {
  const edits = {
    startFrame: 10,
    endFrame: 48000,
    gain: 0.8,
    reversed: true,
    pitchSemitones: 12,
    timeStretch: 1.5,
    fadeInFrames: 100,
    fadeOutFrames: 100,
  };
  test("편집과 변환 중·실패·적용 결과를 구분한다", () => {
    expect(
      bridgeCommandSchema.parse({
        ...command,
        operation: { type: "sample.setEdits", edits },
      }).operation.type,
    ).toBe("sample.setEdits");
    expect(
      commandResultSchema.parse({
        commandId: "render-1",
        status: "pending",
        revision: 0,
      }).status,
    ).toBe("pending");
    expect(
      commandResultSchema.parse({
        commandId: "render-1",
        status: "failed",
        revision: 0,
        code: "RENDER_INTERRUPTED",
        message: "적용하지 않음",
      }).status,
    ).toBe("failed");
  });
  test.each([
    { startFrame: 48000 },
    { endFrame: 0 },
    { endFrame: 48000 * 120 + 1 },
    { startFrame: 0.5 },
    { gain: NaN },
    { gain: 1.01 },
    { reversed: "true" },
    { pitchSemitones: 25 },
    { timeStretch: 0.49 },
    { timeStretch: 2.01 },
    { fadeInFrames: 72000 },
    { fadeOutFrames: -1 },
    { path: "/private/wav" },
  ])("경계와 모르는 필드를 거절한다: %j", (changes) => {
    expect(sampleEditsSchema.safeParse({ ...edits, ...changes }).success).toBe(
      false,
    );
  });
});

describe("프로젝트 보관·열기 계약", () => {
  test.each(["project.savePackage", "project.openPackage"])(
    "%s는 네이티브 선택기만 연다",
    (type) => {
      expect(
        bridgeCommandSchema.safeParse({ ...command, operation: { type } })
          .success,
      ).toBe(true);
      expect(
        bridgeCommandSchema.safeParse({
          ...command,
          operation: { type, path: "/private/arbitrary.ayotbi" },
        }).success,
      ).toBe(false);
    },
  );
});
