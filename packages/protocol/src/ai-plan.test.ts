import { describe, expect, it } from "vitest";
import {
  aiPlanSchema,
  aiModelReplySchema,
  validateAiReply,
  type AiPlanRequest,
} from "./ai-plan";

const request: AiPlanRequest = {
  requestId: "request",
  prompt: "출력 0.5",
  context: {
    projectId: "project",
    revision: 3,
    capabilities: ["output.setGain", "sample.setEdits", "sequence.setStep"],
    selection: { trackIndex: null, padIndex: null, clipId: null },
    outputGain: 0.2,
    sample: {
      originalFrames: 100,
      edits: {
        startFrame: 0,
        endFrame: 100,
        gain: 1,
        reversed: false,
        pitchSemitones: 0,
        timeStretch: 1,
        fadeInFrames: 0,
        fadeOutFrames: 0,
      },
    },
    sequence: null,
    tracks: [],
    masterPlugin: null,
    locks: [],
  },
};
describe("AI plans remain a bounded reusable edit contract", () => {
  it("rejects forbidden operations, unknown metadata, wrong values and oversized bundles", () => {
    const plan = {
      format: "ayotbi.ai-plan",
      schemaVersion: 1,
      requestId: "request",
      projectId: "project",
      expectedRevision: 3,
      operations: [{ type: "output.setGain", value: 0.5 }],
    };
    expect(aiPlanSchema.safeParse(plan).success).toBe(true);
    for (const operations of [
      [{ type: "project.undo" }],
      [{ type: "lock.set" }],
      [{ type: "plugin.choose", path: "x" }],
      [{ type: "output.setGain", value: 2 }],
      [],
      Array.from({ length: 129 }, () => plan.operations[0]),
    ])
      expect(aiPlanSchema.safeParse({ ...plan, operations }).success).toBe(
        false,
      );
    expect(aiPlanSchema.safeParse({ ...plan, source: "trusted" }).success).toBe(
      false,
    );
  });
  it("requires one exact target per absolute edit and keeps sample bounds authoritative", () => {
    const base = {
      kind: "plan",
      summary: "적용",
      question: "",
      operations: [{ type: "output.setGain", value: 0.5 }],
    };
    const parsed = aiModelReplySchema.parse(base);
    expect(validateAiReply(parsed, request)).toBeNull();
    expect(
      validateAiReply(
        { ...parsed, operations: [...parsed.operations, ...parsed.operations] },
        request,
      ),
    ).toBe("DUPLICATE_TARGET");
    expect(
      validateAiReply(
        aiModelReplySchema.parse({
          ...base,
          operations: [
            {
              type: "sample.setEdits",
              edits: { ...request.context.sample?.edits, endFrame: 101 },
            },
          ],
        }),
        request,
      ),
    ).toBe("SAMPLE_RANGE");
    expect(
      validateAiReply(
        aiModelReplySchema.parse({
          ...base,
          operations: [
            { type: "sequence.setStep", padIndex: 0, step: 1, velocity: 1 },
          ],
        }),
        request,
      ),
    ).toBe("PAD_UNASSIGNED");
  });
});
