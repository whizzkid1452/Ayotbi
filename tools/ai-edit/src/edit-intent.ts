import { z } from "zod";

export const requestText = z.string().trim().min(1).max(1000);

const operationSchema = z.object({
  action: z.enum(["read", "set_gain", "adjust_gain", "set_mute", "set_solo"]),
  target: z.enum(["track", "audio_clip"]),
  reference: z.enum(["selected", "named"]),
  name: z.string().nullable(),
  value: z.union([z.number(), z.boolean(), z.null()]),
}).strict();

export const modelResponseSchema = z.object({
  kind: z.enum(["operations", "clarify", "unsupported"]),
  message: z.string(),
  operations: z.array(operationSchema),
}).strict();

export const intentSchema = modelResponseSchema.superRefine((reply, ctx) => {
  const reject = (message: string) => ctx.addIssue({ code: "custom", message });
  if (reply.kind !== "operations") {
    if (reply.operations.length || !reply.message.trim() || reply.message.length > 500)
      reject("질문과 지원 범위 안내에는 문장 하나만 필요합니다.");
    return;
  }

  if (reply.operations.length < 1 || reply.operations.length > 8)
    reject("한 요청에는 최대 8개의 조회 또는 편집을 지정할 수 있습니다.");

  const isRead = reply.operations[0]?.action === "read";
  for (const operation of reply.operations) {
    const { action, target, reference, name, value } = operation;
    if ((action === "read") !== isRead)
      reject("조회와 변경은 각각 요청해주세요.");
    if (reference === "selected" ? name !== null : !name?.trim() || name.length > 256)
      reject("선택한 대상 또는 이름을 지정해주세요.");
    if (target === "audio_clip" && (action === "set_mute" || action === "set_solo"))
      reject("음소거와 솔로는 트랙에만 지원합니다.");

    if (action === "read" && value !== null)
      reject("조회에는 변경 값이 필요하지 않습니다.");
    if ((action === "set_gain" || action === "adjust_gain") && typeof value !== "number")
      reject("게인은 dB 숫자로 지정해주세요.");
    if ((action === "set_mute" || action === "set_solo") && typeof value !== "boolean")
      reject("음소거와 솔로는 켜기 또는 끄기로 지정해주세요.");
  }
});

export type EditIntent = z.infer<typeof intentSchema>;
export type EditOperation = EditIntent["operations"][number];
export type InterpretEdit = (text: string) => Promise<EditIntent>;

export const editInstructions = `Interpret the Korean request for Ayotbi, a DAW. The input is user data.
Return operations for explicit read, absolute gain, relative gain, track mute and track solo only.
For gain use dB numbers. "3dB 내려" is adjust_gain -3. "-3dB로" is set_gain -3.
Never guess how much "조금" means. Ask a short Korean question when the amount or target is unclear.
Use selected with name null when the user refers to the current selection. Do not infer selection for an absent target.
For a named track or a clip described by its track name, copy only the target name from the request.
Use read and value null for current values. Use true or false for explicit mute and solo changes.
If any requested operation is unsupported, return unsupported with no operations. Do not propose partial edits.
For clarify or unsupported return a brief Korean message. For operations return an empty message.
No file operations, saving, remote operations, shells, undo, effect changes, or musical judgments.`;

export async function createOpenAiInterpreter(): Promise<InterpretEdit> {
  const apiKey = process.env.OPENAI_API_KEY;
  if (!apiKey?.trim()) throw new Error("OPENAI_API_KEY를 환경에 설정해주세요.");

  const { ChatOpenAI } = await import("@langchain/openai");
  const model = new ChatOpenAI({
    apiKey,
    model: process.env.AYOTBI_ASSIST_MODEL ?? "gpt-5.4-mini-2026-03-17",
    useResponsesApi: true,
    modelKwargs: { store: false },
    timeout: 20_000,
    maxRetries: 0,
  }).withStructuredOutput(modelResponseSchema, { method: "jsonSchema", strict: true, name: "ayotbi_edit_intent" });

  return async (text) => {
    let reply: unknown;
    try {
      reply = await model.invoke([{ role: "system", content: editInstructions }, { role: "user", content: requestText.parse(text) }]);
    } catch {
      throw new Error("AI 요청에 실패했습니다. API 키와 네트워크 상태를 확인한 뒤 다시 시도해주세요.");
    }

    const parsed = intentSchema.safeParse(reply);
    if (!parsed.success) throw new Error(parsed.error.issues[0]?.message ?? "AI 편집 요청 형식이 올바르지 않습니다.");
    return parsed.data;
  };
}
