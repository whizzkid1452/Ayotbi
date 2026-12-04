import { z } from "zod";

import { diagnosticEvent, diagnosticSpan } from "./diagnostics.js";
import { createOpenAiInterpreter, editInstructions, intentSchema, modelResponseSchema, requestText,
  type InterpretEdit } from "./edit-intent.js";

export const modelChoice = z.enum(["auto", "gpt", "claude"]);
export type ModelChoice = z.infer<typeof modelChoice>;

const hostedSession = z.object({ origin: z.url(), token: z.string().regex(/^[A-Za-z0-9_-]{43}$/) });
const hostedIntent = z.object({ intent: intentSchema });
const qwenTimeoutMs = 20_000;
const hostedTimeoutMs = 23_000;

export async function createInterpreter(model: ModelChoice, readHostedSession?: () => Promise<unknown>): Promise<InterpretEdit> {
  if (model === "gpt") {
    const interpret = await createOpenAiInterpreter();
    return (text) => diagnosticSpan({ stage: "model_request", fields: { provider: "openai" }, run: () => interpret(text) });
  }

  if (model === "claude") {
    const apiKey = process.env.ANTHROPIC_API_KEY;
    if (!apiKey?.trim()) throw new Error("Claude를 사용하려면 ANTHROPIC_API_KEY를 설정해주세요.");

    const { ChatAnthropic } = await import("@langchain/anthropic");
    const client = new ChatAnthropic({
      apiKey, model: process.env.AYOTBI_ASSIST_CLAUDE_MODEL ?? "claude-sonnet-5-5",
      maxTokens: 1500, maxRetries: 0,
    }).withStructuredOutput(modelResponseSchema, { name: "ayotbi_edit_intent" });

    return (text) => diagnosticSpan({
      stage: "model_request", fields: { provider: "anthropic", timeout_ms: 20_000 },
      run: async () => intentSchema.parse(await client.invoke([
        { role: "system", content: editInstructions }, { role: "user", content: requestText.parse(text) },
      ], { signal: AbortSignal.timeout(20_000) })),
    });
  }

  const apiKey = process.env.DASHSCOPE_API_KEY;
  if (!apiKey?.trim()) {
    if (readHostedSession) return createHostedInterpreter(readHostedSession);
    throw new Error("Auto를 사용하려면 DASHSCOPE_API_KEY를 설정해주세요.");
  }

  const { ChatOpenAI } = await import("@langchain/openai");
  const format = JSON.stringify(z.toJSONSchema(modelResponseSchema));
  const modelName = process.env.AYOTBI_ASSIST_QWEN_MODEL ?? "qwen3.8-flash";
  const baseURL = process.env.AYOTBI_ASSIST_QWEN_BASE_URL ?? "https://dashscope-intl.aliyuncs.com/compatible-mode/v1";
  const provider = /^http:\/\/(?:127\.0\.0\.1|localhost|\[::1\])(?=[:/]|$)/.test(baseURL) ? "ollama" : "qwen";
  const client = new ChatOpenAI({
    apiKey, model: modelName,
    configuration: { baseURL },
    useResponsesApi: false, timeout: qwenTimeoutMs, maxRetries: 0, maxTokens: 1500,
    modelKwargs: { enable_thinking: false, response_format: { type: "json_object" } },
  });

  return async (text) => {
    const reply = await diagnosticSpan({
      stage: "model_request", fields: { provider, model: modelName, timeout_ms: qwenTimeoutMs },
      run: () => client.invoke([
        { role: "system", content: editInstructions + "\nReturn a JSON object matching this schema: " + format },
        { role: "user", content: requestText.parse(text) },
      ]),
      summarize: (message) => ({
        http_status: 200, input_tokens: message.usage_metadata?.input_tokens,
        output_tokens: message.usage_metadata?.output_tokens,
        finish_reason: z.string().safeParse(message.response_metadata.finish_reason).data,
      }),
    });

    return diagnosticSpan({
      stage: "model_validation", run: () => {
        if (typeof reply.content !== "string") throw new Error("Auto의 편집 응답을 읽을 수 없습니다.");
        return intentSchema.parse(JSON.parse(reply.content));
      },
      summarize: (intent) => ({ result_kind: intent.kind }),
    });
  };
}

function createHostedInterpreter(readSession: () => Promise<unknown>): InterpretEdit {
  return async (input) => {
    const text = requestText.parse(input);
    const { origin, token } = hostedSession.parse(await readSession());
    const url = new URL(origin);
    const loopback = url.protocol === "http:" && url.hostname === "127.0.0.1";
    if ((!loopback && url.protocol !== "https:") || url.pathname !== "/"
        || url.username || url.password || url.search || url.hash)
      throw new Error("AI 편집 서버 주소를 확인해주세요.");

    let response: Response;
    try {
      response = await diagnosticSpan({
        stage: "model_request", fields: { provider: "hosted", timeout_ms: hostedTimeoutMs },
        run: () => fetch(new URL("/v1/assistant/interpret", url), {
          method: "POST",
          headers: { authorization: `Bearer ${token}`, "content-type": "application/json" },
          body: JSON.stringify({ text }),
          redirect: "error",
          signal: AbortSignal.timeout(hostedTimeoutMs),
        }),
        summarize: (result) => ({ http_status: result.status }),
      });
    } catch {
      throw new Error("AI 편집 서버에 연결할 수 없습니다. 잠시 후 다시 시도해주세요.");
    }

    const requestId = response.headers.get("x-request-id");
    const serverRequestId = requestId && /^[A-Za-z0-9_-]{43}$/.test(requestId) ? requestId : undefined;
    diagnosticEvent("hosted_response", { http_status: response.status, server_request_id: serverRequestId },
      response.ok ? "ok" : "error");
    switch (response.status) {
      case 200:
        return diagnosticSpan({
          stage: "model_validation",
          run: async () => hostedIntent.parse(await response.json()).intent,
          summarize: (intent) => ({ result_kind: intent.kind }),
        });
      case 401:
      case 403:
        throw new Error("AI 편집을 사용하려면 도구 → 협업 계정에서 다시 로그인해주세요.");
      case 429:
        throw new Error("오늘 사용할 수 있는 Qwen 요청을 모두 사용했습니다.");
      default:
        throw new Error("AI 편집 서버가 요청을 처리하지 못했습니다. 잠시 후 다시 시도해주세요.");
    }
  };
}
