import { describe, expect, it } from "vitest";
import { projectDocumentSchema } from "./project-document";
import {
  assetMetadataSchema,
  projectDocumentV2Schema,
  projectHistoryV2Schema,
} from "./project-v2";
import v1 from "./fixtures/project-v1.json";
import nativeV2 from "./fixtures/project-v2.json";
import nativeHistoryV2 from "./fixtures/history-v2.json";

const project = () => ({
  format: "ayotbi.project",
  schemaVersion: 2,
  id: "format-test",
  revision: 4,
  sampleRate: 48000,
  timeSignature: "4/4",
  ticksPerBeat: 960,
  lengthBars: 8,
  assets: [],
  plugins: [],
  candidateRecipes: [],
  state: {
    mode: "preview",
    preview: null,
    tempoBpm: 120,
    pads: Array.from({ length: 16 }, () => ({
      assetId: "",
      steps: Array<number>(128).fill(0),
      edits: null,
    })),
    clips: [],
    tracks: Array.from({ length: 8 }, () => ({
      gain: 1,
      pan: 0,
      muted: false,
      solo: false,
      pluginInstanceId: null,
    })),
    masterPluginInstanceId: null,
    masterBypassed: false,
    outputGain: 0.2,
    locks: [],
  },
});
describe("portable project v2", () => {
  it("accepts the real native conversion fixture without discarding fields", () => {
    const document = projectDocumentV2Schema.parse(nativeV2);
    const history = projectHistoryV2Schema.parse(nativeHistoryV2);
    expect(document.state.preview?.edits?.timeStretch).toBe(2);
    expect(document.state.preview?.edits?.fadeOutFrames).toBe(40);
    expect(document.assets[0]?.frameCount).toBe(48);
    expect(history.entries[0]?.origin).toBe("migration-surrogate");
    expect(document.candidateRecipes[0]?.recipe.seed).toBe(42);
  });
  it("keeps the strict original v1 validator", () => {
    expect(projectDocumentSchema.safeParse(v1).success).toBe(true);
    expect(projectDocumentSchema.safeParse(project()).success).toBe(false);
    expect(projectDocumentV2Schema.safeParse(v1).success).toBe(false);
  });
  it("roundtrips preview and pattern modes without inventing samples", () => {
    const document = projectDocumentV2Schema.parse(project());
    expect(
      projectDocumentV2Schema.parse(JSON.parse(JSON.stringify(document))),
    ).toEqual(document);
    expect(document.state.preview).toBeNull();
    expect(
      projectDocumentV2Schema.safeParse({ ...document, unexpected: true })
        .success,
    ).toBe(false);
  });
  it("preserves stretch and fades in rendered output frames", () => {
    const document = project();
    const hash = "a".repeat(64);
    const asset = {
      id: hash,
      name: "source.wav",
      content: { sha256: hash, byteLength: 100 },
      format: "wav",
      sampleRate: 48000,
      channels: 1,
      frameCount: 100,
      sourceBpm: null,
      rights: { basis: "unknown", reference: "" },
    };
    const value = {
      ...document,
      assets: [asset],
      state: {
        ...document.state,
        preview: {
          assetId: hash,
          edits: {
            startFrame: 0,
            endFrame: 100,
            gain: 1,
            reversed: false,
            pitchSemitones: 0,
            timeStretch: 2,
            fadeInFrames: 100,
            fadeOutFrames: 100,
          },
        },
      },
    };
    expect(projectDocumentV2Schema.safeParse(value).success).toBe(true);
    expect(
      projectDocumentV2Schema.safeParse({ ...value, assets: [] }).success,
    ).toBe(false);
  });
  it("rejects contradictory master bypass references", () => {
    const document = project();
    const plugin = {
      id: "master",
      format: "vst3",
      identifierKind: "juce-vst3-uniqueId",
      pluginId: "42",
      name: "Fixture",
      vendor: "Fixture",
      version: "1",
      architecture: "arm64",
      bypassed: true,
      state: { sha256: "a".repeat(64), byteLength: 1 },
      parameters: [],
    };
    const state = { ...document.state, masterPluginInstanceId: "master" };
    expect(
      projectDocumentV2Schema.safeParse({
        ...document,
        state,
        plugins: [plugin],
      }).success,
    ).toBe(false);
    expect(
      projectDocumentV2Schema.safeParse({
        ...document,
        state: { ...state, masterBypassed: true },
        plugins: [plugin],
      }).success,
    ).toBe(true);
  });
  it("records unknown rights without asserting approval", () => {
    expect(
      assetMetadataSchema.safeParse({
        sourceBpm: null,
        rights: { basis: "unknown", reference: "" },
      }).success,
    ).toBe(true);
    expect(
      assetMetadataSchema.safeParse({
        sourceBpm: 80,
        rights: { basis: "licensed", reference: "" },
      }).success,
    ).toBe(false);
    expect(
      assetMetadataSchema.safeParse({
        sourceBpm: 0,
        rights: { basis: "unknown", reference: "" },
      }).success,
    ).toBe(false);
  });
  it("requires explicit origin and connected history references", () => {
    const a = { sha256: "a".repeat(64), byteLength: 100 },
      b = { sha256: "b".repeat(64), byteLength: 100 };
    const history = {
      format: "ayotbi.history",
      schemaVersion: 2,
      projectId: "format-test",
      documentRevision: 4,
      cursor: 1,
      entries: [
        {
          commandId: "migration-1",
          origin: "migration-surrogate",
          beforeCheckpoint: a,
          afterCheckpoint: b,
        },
      ],
    };
    expect(projectHistoryV2Schema.safeParse(history).success).toBe(true);
    expect(
      projectHistoryV2Schema.safeParse({ ...history, cursor: 2 }).success,
    ).toBe(false);
    expect(
      projectHistoryV2Schema.safeParse({
        ...history,
        entries: [{ ...history.entries[0], origin: "original" }],
      }).success,
    ).toBe(false);
  });
});
