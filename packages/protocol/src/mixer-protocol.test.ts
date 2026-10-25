import { describe, expect, test } from "vitest";
import { bridgeCommandSchema } from "./bridge-protocol";
import { mixerSnapshotSchema } from "./mixer-protocol";

const mix = {
  type: "mixer.setTrack",
  trackIndex: 7,
  gain: 0.7,
  pan: -1,
  muted: false,
  solo: true,
};
const command = (operation: unknown) => ({
  protocolVersion: 4,
  projectId: "bridge-aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
  commandId: "mix-1",
  expectedRevision: 0,
  operation,
});

describe("8트랙 믹서 계약", () => {
  test("마지막 오디오 트랙과 실제 파라미터 인덱스를 허용한다", () => {
    expect(bridgeCommandSchema.parse(command(mix)).operation).toEqual(mix);
    expect(
      bridgeCommandSchema.safeParse(
        command({
          type: "track.setPluginParameter",
          trackIndex: 0,
          index: 1024,
          value: 0.5,
        }),
      ).success,
    ).toBe(true);
  });
  test.each([
    { ...mix, trackIndex: 8 },
    { ...mix, gain: NaN },
    { ...mix, gain: 1.1 },
    { ...mix, pan: -1.01 },
    { ...mix, solo: "true" },
    { ...mix, trackIndex: 0.5 },
    {
      type: "track.choosePlugin",
      trackIndex: 0,
      path: "/private/arbitrary.vst3",
    },
    { type: "track.setPluginParameter", trackIndex: 0, index: -1, value: 0.5 },
    { type: "track.setPluginBypass", trackIndex: 0, bypassed: 1 },
  ])("잘못된 값과 웹 경로를 거절한다: %j", (operation) => {
    expect(bridgeCommandSchema.safeParse(command(operation)).success).toBe(
      false,
    );
  });
  test("스냅샷은 8개의 순서가 고정된 트랙과 4개 효과 한도를 검사한다", () => {
    const snapshot = {
      tracks: Array.from({ length: 8 }, (_, trackIndex) => ({
        trackIndex,
        gain: 1,
        pan: 0,
        muted: false,
        solo: false,
        plugin: null,
        compensationFrames: 0,
      })),
      pluginCount: 4,
      legacyMaster: true,
      latencyFrames: 0,
      error: "",
    };
    expect(mixerSnapshotSchema.safeParse(snapshot).success).toBe(true);
    expect(
      mixerSnapshotSchema.safeParse({ ...snapshot, pluginCount: 5 }).success,
    ).toBe(false);
    expect(
      mixerSnapshotSchema.safeParse({
        ...snapshot,
        tracks: snapshot.tracks.slice(1),
      }).success,
    ).toBe(false);
  });
});
