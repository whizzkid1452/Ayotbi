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
