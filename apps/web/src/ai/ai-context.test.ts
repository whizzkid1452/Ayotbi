import { expect, test } from "vitest";
import { bridgeSnapshotSchema, PROTOCOL_VERSION } from "@ayotbi/protocol";
import { createAiContext } from "./ai-context";

test("cloud projection excludes filenames, waveforms, opaque state, paths, authentication and asset hashes", () => {
  const snapshot = bridgeSnapshotSchema.parse({
    protocolVersion: PROTOCOL_VERSION,
    projectId: "bridge-aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
    revision: 2,
    playing: false,
    outputGain: 0.5,
    sample: {
      name: "private-client-take.wav",
      assetId: "a".repeat(64),
      duration: 1,
      waveform: [0.1],
      originalFrames: 48000,
      edits: {
        startFrame: 0,
        endFrame: 48000,
        gain: 1,
        reversed: false,
        pitchSemitones: 0,
        timeStretch: 1,
        fadeInFrames: 0,
        fadeOutFrames: 0,
      },
    },
    plugin: {
      name: "UAD Example",
      manufacturer: "Universal Audio",
      version: "1.2",
      bypassed: false,
      parameters: [{ index: 3, name: "Threshold", value: 0.4 }],
    },
    canUndo: false,
    canRedo: false,
    audioDevice: "Private Studio",
    lastError: "/Users/private/secret.wav",
  });
  const projected = createAiContext(snapshot, {
    trackIndex: null,
    padIndex: null,
    clipId: null,
  });
  const wire = JSON.stringify(projected);
  for (const forbidden of [
    "private-client",
    "Private Studio",
    "waveform",
    "samplePath",
    "/Users",
    "a".repeat(64),
    "pluginState",
    "token",
    "pairing",
  ])
    expect(wire).not.toContain(forbidden);
  expect(projected.masterPlugin?.parameters[0]).toEqual({
    index: 3,
    name: "Threshold",
    value: 0.4,
  });
  expect(projected.sample?.originalFrames).toBe(48000);
});
