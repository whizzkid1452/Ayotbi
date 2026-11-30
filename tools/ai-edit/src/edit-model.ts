import { z } from "zod";

import { createOpenAiInterpreter, editInstructions, intentSchema, modelResponseSchema, requestText,
  type InterpretEdit } from "./edit-intent.js";

export const modelChoice = z.enum(["auto", "gpt", "claude"]);
export type ModelChoice = z.infer<typeof modelChoice>;

export async function createInterpreter(model: ModelChoice): Promise<InterpretEdit> {
  if (model === "gpt") return createOpenAiInterpreter();

  if (model === "claude") {
    const apiKey = process.env.ANTHROPIC_API_KEY;
    if (!apiKey?.trim()) throw new Error("Claude를 사용하려면 ANTHROPIC_API_KEY를 설정해주세요.");

    const { ChatAnthropic } = await import("@langchain/anthropic");
    const client = new ChatAnthropic({
      apiKey, model: process.env.AYOTBI_ASSIST_CLAUDE_MODEL ?? "claude-sonnet-5-5",
      maxTokens: 1500, maxRetries: 0,
    }).withStructuredOutput(modelResponseSchema, { name: "ayotbi_edit_intent" });

    return async (text) => intentSchema.parse(await client.invoke([
      { role: "system", content: editInstructions }, { role: "user", content: requestText.parse(text) },
    ], { signal: AbortSignal.timeout(20_000) }));
  }

  const apiKey = process.env.DASHSCOPE_API_KEY;
  if (!apiKey?.trim()) throw new Error("Auto를 사용하려면 DASHSCOPE_API_KEY를 설정해주세요.");

  const { ChatOpenAI } = await import("@langchain/openai");
  const format = JSON.stringify(z.toJSONSchema(modelResponseSchema));
  const client = new ChatOpenAI({
    apiKey, model: process.env.AYOTBI_ASSIST_QWEN_MODEL ?? "qwen3.8-flash",
    configuration: { baseURL: process.env.AYOTBI_ASSIST_QWEN_BASE_URL ?? "https://dashscope-intl.aliyuncs.com/compatible-mode/v1" },
    useResponsesApi: false, timeout: 20_000, maxRetries: 0, maxTokens: 1500,
    modelKwargs: { enable_thinking: false, response_format: { type: "json_object" } },
  });

  return async (text) => {
    const reply = await client.invoke([
      { role: "system", content: editInstructions + "\nReturn a JSON object matching this schema: " + format },
      { role: "user", content: requestText.parse(text) },
    ]);
    if (typeof reply.content !== "string") throw new Error("Auto의 편집 응답을 읽을 수 없습니다.");

    return intentSchema.parse(JSON.parse(reply.content));
  };
}
