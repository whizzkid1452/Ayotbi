import { describe, expect, test } from "vitest";
import { bridgeCommandSchema, PROTOCOL_VERSION } from "./bridge-protocol";
import { sequenceSnapshotSchema } from "./sequence-protocol";

const command = (operation: unknown) => ({
  protocolVersion: PROTOCOL_VERSION,
  projectId: "bridge-aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
  commandId: "sequence-1",
  expectedRevision: 0,
  operation,
});
const clip = {
  type: "sequence.placeClip",
  clipId: "clip-1",
  assetId: "a".repeat(64),
  trackIndex: 7,
  startTick: 30480,
  lengthTicks: 240,
};
const sequence = () => ({
  enabled: false,
  tempoBpm: 120,
  pads: Array.from({ length: 16 }, () => ({
    assetId: "",
    steps: Array<number>(128).fill(0),
  })),
  clips: [],
});

describe("16패드·8마디 스케줄 계약", () => {
  const edits = {
    startFrame: 2400,
    endFrame: 12000,
    gain: 0.5,
    reversed: true,
    pitchSemitones: 12,
    timeStretch: 1.5,
    fadeInFrames: 240,
    fadeOutFrames: 480,
  };
  test("패드와 클립에 독립적인 샘플 편집을 보존하고 기존 원본 문서도 읽는다", () => {
    const pad = {
      type: "sequence.assignPad",
      padIndex: 0,
      assetId: clip.assetId,
      edits,
    };
    expect(bridgeCommandSchema.safeParse(command(pad)).success).toBe(true);
    expect(
      bridgeCommandSchema.safeParse(command({ ...clip, edits })).success,
    ).toBe(true);
    expect(
      bridgeCommandSchema.safeParse(command({ ...pad, edits: null })).success,
    ).toBe(true);
    expect(sequenceSnapshotSchema.safeParse(sequence()).success).toBe(true);
    const edited = sequence();
    expect(
      sequenceSnapshotSchema.safeParse({
        ...edited,
        pads: edited.pads.map((entry, index) =>
          index ? entry : { ...entry, assetId: clip.assetId, edits },
        ),
      }).success,
    ).toBe(true);
  });
  test.each([
    { ...edits, endFrame: edits.startFrame },
    { ...edits, pitchSemitones: 25 },
    { ...edits, timeStretch: 0.49 },
    { ...edits, gain: NaN },
    { ...edits, fadeInFrames: 14401 },
    { ...edits, sourcePath: "/private/sample.wav" },
  ])("편집 region의 잘못된 값과 추가 필드를 거절한다: %j", (value) => {
    expect(
      bridgeCommandSchema.safeParse(command({ ...clip, edits: value })).success,
    ).toBe(false);
  });
  test("마지막 패드와 마지막 스텝, 8마디 끝까지의 클립을 허용한다", () => {
    expect(
      bridgeCommandSchema.safeParse(
        command({
          type: "sequence.setStep",
          padIndex: 15,
          step: 127,
          velocity: 1,
        }),
      ).success,
    ).toBe(true);
    expect(bridgeCommandSchema.safeParse(command(clip)).success).toBe(true);
    expect(sequenceSnapshotSchema.safeParse(sequence()).success).toBe(true);
  });
  test.each([
    { type: "sequence.setStep", padIndex: 16, step: 0, velocity: 1 },
    { type: "sequence.setStep", padIndex: 0, step: 128, velocity: 1 },
    { type: "sequence.setStep", padIndex: 0, step: 1, velocity: NaN },
    { type: "sequence.setTempo", tempoBpm: 19 },
    { type: "sequence.setTempo", tempoBpm: 301 },
    { ...clip, trackIndex: 0 },
    { ...clip, lengthTicks: 241 },
    { ...clip, startTick: 1.5 },
    { ...clip, assetId: "../sample.wav" },
    { ...clip, unexpected: true },
  ])("범위를 벗어나거나 경로를 전달하는 명령은 거절한다: %j", (operation) => {
    expect(bridgeCommandSchema.safeParse(command(operation)).success).toBe(
      false,
    );
  });
  test("패드·스텝 개수와 클립 식별자 중복을 검사한다", () => {
    const missing = sequence();
    missing.pads.pop();
    expect(sequenceSnapshotSchema.safeParse(missing).success).toBe(false);
    const invalid = sequence();
    invalid.pads[0]?.steps.push(0);
    expect(sequenceSnapshotSchema.safeParse(invalid).success).toBe(false);
    const unassigned = sequence();
    if (unassigned.pads[0]) unassigned.pads[0].steps[0] = 1;
    expect(sequenceSnapshotSchema.safeParse(unassigned).success).toBe(false);
    const placement = {
      clipId: clip.clipId,
      assetId: clip.assetId,
      trackIndex: clip.trackIndex,
      startTick: clip.startTick,
      lengthTicks: clip.lengthTicks,
    };
    expect(
      sequenceSnapshotSchema.safeParse({
        ...sequence(),
        clips: [placement, placement],
      }).success,
    ).toBe(false);
  });
});
