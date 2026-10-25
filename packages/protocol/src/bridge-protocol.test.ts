import { describe, expect, test } from "vitest";
import {
  bridgeCommandSchema,
  bridgeSnapshotSchema,
  exportStatusSchema,
} from "./bridge-protocol";

const command = {
  protocolVersion: 2,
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

  test("웹 스냅샷에는 로컬 경로와 플러그인 바이너리를 노출하지 않는다", () => {
    const snapshot = {
      protocolVersion: 2,
      projectId: "phase0",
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
