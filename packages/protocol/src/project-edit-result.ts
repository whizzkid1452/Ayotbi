import { z } from "zod";
import { projectIdSchema, projectRevisionSchema } from "./project-document";

const resultIdentity = {
  format: z.literal("ayotbi.edit-result"),
  schemaVersion: z.literal(1),
  commandId: projectIdSchema,
  projectId: projectIdSchema,
};

export const projectEditResultSchema = z
  .discriminatedUnion("status", [
    z.strictObject({
      ...resultIdentity,
      status: z.literal("pending"),
      acceptedRevision: projectRevisionSchema,
    }),
    z.strictObject({
      ...resultIdentity,
      status: z.literal("applied"),
      previousRevision: projectRevisionSchema,
      revision: projectRevisionSchema,
    }),
    z.strictObject({
      ...resultIdentity,
      status: z.literal("rejected"),
      code: z.enum([
        "INVALID_COMMAND",
        "PROJECT_MISMATCH",
        "REVISION_CONFLICT",
        "REVISION_EXHAUSTED",
        "TARGET_NOT_FOUND",
        "INVALID_RANGE",
        "LOCKED",
        "EXPLICIT_LOCK_CHANGE_REQUIRED",
        "COMMAND_ID_REUSED",
        "UNSUPPORTED_OPERATION",
      ]),
      revision: projectRevisionSchema,
    }),
    z.strictObject({
      ...resultIdentity,
      status: z.literal("failed"),
      code: z.enum(["RESOURCE_UNAVAILABLE", "APPLY_FAILED", "SAVE_FAILED"]),
      rollback: z.enum(["restored", "unverified"]),
      lastKnownRevision: projectRevisionSchema,
    }),
  ])
  .superRefine((result, context) => {
    if (
      result.status === "applied" &&
      result.revision !== result.previousRevision + 1
    )
      context.addIssue({
        code: "custom",
        message: "적용 리비전은 한 번만 증가",
      });
  });

export type ProjectEditResult = z.infer<typeof projectEditResultSchema>;
