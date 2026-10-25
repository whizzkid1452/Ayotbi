import { describe, expect, test } from "vitest";
import { bridgeCommandSchema } from "./bridge-protocol";
import { branchSnapshotSchema } from "./branch-protocol";

const command = (operation: unknown) => ({
  protocolVersion: 4,
  projectId: "bridge-aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
  commandId: "branch-request",
  expectedRevision: 7,
  operation,
});
const generate = {
  type: "branch.generate",
  padIndex: 3,
  startBar: 6,
  barCount: 2,
  seed: 42,
};
describe("세 후보 비교 계약", () => {
  test("선택 범위와 재현 가능한 seed를 가진 요청만 허용한다", () => {
    expect(bridgeCommandSchema.parse(command(generate)).operation).toEqual(
      generate,
    );
    for (const invalid of [
      { ...generate, startBar: 7 },
      { ...generate, barCount: 0 },
      { ...generate, padIndex: 16 },
      { ...generate, seed: -1 },
      { ...generate, seed: 4294967296 },
      { ...generate, seed: 1.5 },
      { ...generate, source: "candidate" },
      { ...generate, samplePath: "/private/audio.wav" },
    ])
      expect(bridgeCommandSchema.safeParse(command(invalid)).success).toBe(
        false,
      );
  });
  test("선택은 native 후보와 재현 정보를 받으며 임의 계획과 원본 선택을 거절한다", () => {
    const select = {
      type: "branch.select",
      branchId: "local-branch",
      candidateId: "a",
      recipe: {
        recipeVersion: 1,
        seed: 42,
        padIndex: 3,
        startBar: 6,
        barCount: 2,
        projectId: "project-id",
        baselineRevision: 7,
      },
    };
    expect(bridgeCommandSchema.safeParse(command(select)).success).toBe(true);
    expect(
      bridgeCommandSchema.safeParse(
        command({
          ...select,
          operations: [{ type: "output.setGain", value: 1 }],
        }),
      ).success,
    ).toBe(false);
    expect(
      bridgeCommandSchema.safeParse(
        command({ ...select, candidateId: "original" }),
      ).success,
    ).toBe(false);
    expect(
      bridgeCommandSchema.safeParse(command({ ...select, candidateId: "d" }))
        .success,
    ).toBe(false);
    expect(
      bridgeCommandSchema.safeParse(
        command({
          type: "branch.preview",
          branchId: "local-branch",
          candidateId: "original",
        }),
      ).success,
    ).toBe(true);
  });
  test("후보 메타데이터에 baseline과 연산 버전을 보존하고 경로·바이너리는 받지 않는다", () => {
    const snapshot = {
      branchId: "local-branch",
      projectId: "project-id",
      baselineRevision: 7,
      recipeVersion: 1,
      seed: 42,
      padIndex: 3,
      startBar: 6,
      barCount: 2,
      status: "rendering",
      message: "",
      preview: "",
      candidates: [],
    };
    expect(branchSnapshotSchema.parse(snapshot)).toEqual(snapshot);
    expect(
      branchSnapshotSchema.safeParse({ ...snapshot, recipeVersion: 2 }).success,
    ).toBe(false);
    expect(
      branchSnapshotSchema.safeParse({
        ...snapshot,
        path: "/private/audio.wav",
      }).success,
    ).toBe(false);
    expect(
      branchSnapshotSchema.safeParse({ ...snapshot, pluginState: "opaque" })
        .success,
    ).toBe(false);
  });
});
