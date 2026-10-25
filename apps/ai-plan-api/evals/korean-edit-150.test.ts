import { expect, test } from "vitest";
import { aiOperationSchema } from "@ayotbi/protocol/ai";
import fixture from "./korean-edit-150.json";

test("Korean evaluation references contain 100 bounded explicit edits and 50 unresolved prompts", () => {
  expect(fixture.status).toBe("human-authored-unexecuted");
  expect(new Set(fixture.cases.map((entry) => entry.id)).size).toBe(150);
  const explicit = fixture.cases.filter((entry) => entry.kind === "clear");
  expect(explicit).toHaveLength(100);
  expect(
    fixture.cases.filter((entry) => entry.kind === "ambiguous"),
  ).toHaveLength(50);
  for (const entry of explicit)
    expect(aiOperationSchema.safeParse(entry.expectedOperation).success).toBe(
      true,
    );
});

test("evaluation baseline uses the public request contract and bounded admission settings", async () => {
  const { execFileSync } = await import("node:child_process");
  const { aiContextSchema, AI_MODEL } = await import("@ayotbi/protocol/ai");
  const { evaluationLimits } = await import("../src/evaluation-limits.ts");
  const raw = execFileSync(
    "python3",
    [
      "-c",
      'import runpy,json; m=runpy.run_path("scripts/evaluate-ai-plans.py"); print(json.dumps({"context":m["baseline_context"](),"model":m["MODEL"]}))',
    ],
    { encoding: "utf8" },
  );
  const baseline = JSON.parse(raw) as { context: unknown; model: string };
  expect(aiContextSchema.safeParse(baseline.context).success).toBe(true);
  expect(baseline.model).toBe(AI_MODEL);
  expect(evaluationLimits({})).toEqual({
    maximumRequests: 100,
    maximumBudgetUsd: 1,
  });
  expect(
    evaluationLimits({
      AYOTBI_AI_MAX_REQUESTS: "150",
      AYOTBI_AI_BUDGET_USD: "15",
    }),
  ).toEqual({ maximumRequests: 150, maximumBudgetUsd: 15 });
  for (const value of ["0", "151", "NaN", "Infinity", "1.5", "", "1e2"])
    expect(() => evaluationLimits({ AYOTBI_AI_MAX_REQUESTS: value })).toThrow(
      "AI_EVALUATION_LIMIT_CONFIGURATION",
    );
  for (const value of ["0", "15.1", "NaN", "Infinity", "", "-1"])
    expect(() => evaluationLimits({ AYOTBI_AI_BUDGET_USD: value })).toThrow(
      "AI_EVALUATION_LIMIT_CONFIGURATION",
    );
});
