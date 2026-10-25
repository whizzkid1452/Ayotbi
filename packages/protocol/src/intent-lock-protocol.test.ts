import { describe, expect, test } from "vitest";
import {
  bridgeCommandSchema,
  bridgeSnapshotSchema,
  PROTOCOL_VERSION,
} from "./bridge-protocol";
import { intentLocksSchema } from "./intent-lock-protocol";

const lock = {
  type: "lock.set",
  target: { type: "pad", id: "pad-0" },
  locked: true,
};
const command = {
  protocolVersion: PROTOCOL_VERSION,
  projectId: "bridge-aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
  commandId: "lock-kick",
  expectedRevision: 4,
  operation: lock,
};

describe("Intent Locks 실행 계약", () => {
  test("직접 요청한 단일 고정 명령과 명시적 해제를 허용한다", () => {
    expect(bridgeCommandSchema.parse(command)).toEqual(command);
    expect(
      bridgeCommandSchema.safeParse({
        ...command,
        operation: { ...lock, locked: false },
      }).success,
    ).toBe(true);
  });
  test.each([
    { ...lock, target: { type: "pad", id: "pad-16" } },
    { ...lock, target: { type: "track", id: "audio-8" } },
    { ...lock, target: { type: "clip", id: "../project.json" } },
    { ...lock, locked: "false" },
    { ...lock, operations: [{ type: "sequence.setTempo", tempoBpm: 90 }] },
    { ...lock, source: "direct" },
    { ...lock, target: { type: "pad", id: "pad-0", force: true } },
  ])(
    "범위를 벗어나거나 다른 편집을 숨긴 고정 요청을 거절한다: %j",
    (operation) => {
      expect(
        bridgeCommandSchema.safeParse({ ...command, operation }).success,
      ).toBe(false);
    },
  );
  test("클라이언트가 명령 출처를 위조하는 필드를 받지 않는다", () => {
    expect(
      bridgeCommandSchema.safeParse({ ...command, source: "direct" }).success,
    ).toBe(false);
    expect(
      bridgeCommandSchema.safeParse({ ...command, source: "ai" }).success,
    ).toBe(false);
  });
  test("저장·스냅샷 고정 목록의 중복과 알 수 없는 필드를 거절한다", () => {
    expect(intentLocksSchema.safeParse([lock.target]).success).toBe(true);
    expect(
      intentLocksSchema.safeParse([lock.target, lock.target]).success,
    ).toBe(false);
    expect(
      intentLocksSchema.safeParse([{ ...lock.target, unknown: true }]).success,
    ).toBe(false);
    const snapshot = {
      protocolVersion: PROTOCOL_VERSION,
      projectId: "bridge-aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
      revision: 4,
      playing: false,
      outputGain: 0.2,
      sample: null,
      plugin: null,
      canUndo: false,
      canRedo: false,
      audioDevice: "",
      lastError: "",
      locks: [lock.target],
    };
    expect(bridgeSnapshotSchema.safeParse(snapshot).success).toBe(true);
  });
});
