import { z } from "zod";
import {
  blobReferenceSchema,
  projectIdSchema,
  projectRevisionSchema,
} from "./project-document";

export const projectHistorySchema = z
  .strictObject({
    format: z.literal("ayotbi.history"),
    schemaVersion: z.literal(1),
    projectId: projectIdSchema,
    documentRevision: projectRevisionSchema,
    cursor: z.number().int().nonnegative(),
    entries: z
      .array(
        z.strictObject({
          commandId: projectIdSchema,
          beforeCheckpoint: blobReferenceSchema,
          afterCheckpoint: blobReferenceSchema,
        }),
      )
      .max(128),
  })
  .superRefine((history, context) => {
    if (history.cursor > history.entries.length)
      context.addIssue({ code: "custom", message: "Undo 커서 범위 초과" });
    if (
      new Set(history.entries.map((entry) => entry.commandId)).size !==
      history.entries.length
    )
      context.addIssue({ code: "custom", message: "Undo 명령 ID 중복" });
    history.entries.forEach((entry, index) => {
      const previous = history.entries[index - 1];
      if (
        previous &&
        (previous.afterCheckpoint.sha256 !== entry.beforeCheckpoint.sha256 ||
          previous.afterCheckpoint.byteLength !==
            entry.beforeCheckpoint.byteLength)
      )
        context.addIssue({
          code: "custom",
          message: "Undo 체크포인트 연결 불일치",
          path: ["entries", index],
        });
    });
  });

export type ProjectHistory = z.infer<typeof projectHistorySchema>;

export const projectHistoryCommandSchema = z.strictObject({
  format: z.literal("ayotbi.history-command"),
  schemaVersion: z.literal(1),
  commandId: projectIdSchema,
  projectId: projectIdSchema,
  expectedRevision: projectRevisionSchema,
  operation: z.enum(["undo", "redo"]),
});
