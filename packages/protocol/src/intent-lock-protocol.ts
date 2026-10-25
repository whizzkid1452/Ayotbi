import { z } from "zod";

export const intentLockTargetSchema = z.discriminatedUnion("type", [
  z.strictObject({
    type: z.literal("track"),
    id: z.enum([
      "sampler",
      "audio-1",
      "audio-2",
      "audio-3",
      "audio-4",
      "audio-5",
      "audio-6",
      "audio-7",
    ]),
  }),
  z.strictObject({
    type: z.literal("pad"),
    id: z.string().regex(/^pad-(?:[0-9]|1[0-5])$/),
  }),
  z.strictObject({
    type: z.literal("clip"),
    id: z.string().regex(/^[a-zA-Z0-9_-]{1,128}$/),
  }),
]);
export const intentLocksSchema = z
  .array(intentLockTargetSchema)
  .max(152)
  .refine(
    (locks) =>
      new Set(locks.map((lock) => `${lock.type}:${lock.id}`)).size ===
      locks.length,
    "고정 대상 중복",
  );
export const intentLockOperationSchema = z.strictObject({
  type: z.literal("lock.set"),
  target: intentLockTargetSchema,
  locked: z.boolean(),
});
export type IntentLockTarget = z.infer<typeof intentLockTargetSchema>;
