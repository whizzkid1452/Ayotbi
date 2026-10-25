import { z } from "zod";
const normalizedValue = z.number().min(0).max(1);

export const sampleEditsSchema = z
  .strictObject({
    startFrame: z
      .number()
      .int()
      .min(0)
      .max(48000 * 120),
    endFrame: z
      .number()
      .int()
      .min(1)
      .max(48000 * 120),
    gain: normalizedValue,
    reversed: z.boolean(),
    pitchSemitones: z.number().min(-24).max(24),
    timeStretch: z.number().min(0.5).max(2),
    fadeInFrames: z
      .number()
      .int()
      .min(0)
      .max(48000 * 240),
    fadeOutFrames: z
      .number()
      .int()
      .min(0)
      .max(48000 * 240),
  })
  .superRefine((edits, context) => {
    const frames = Math.round(
      (edits.endFrame - edits.startFrame) * edits.timeStretch,
    );
    if (edits.endFrame <= edits.startFrame || frames < 1)
      context.addIssue({
        code: "custom",
        message: "시작보다 뒤에 있는 끝을 선택해 주세요.",
      });
    if (edits.fadeInFrames + edits.fadeOutFrames > frames)
      context.addIssue({
        code: "custom",
        message: "페이드 합계가 편집한 소리 길이를 넘습니다.",
      });
  });
export type SampleEdits = z.infer<typeof sampleEditsSchema>;
