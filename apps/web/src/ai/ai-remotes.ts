import {
  AI_API_URL,
  aiPlanResponseSchema,
  type AiPlanRequest,
} from "@ayotbi/protocol/ai";

export async function aiRequest(
  path: string,
  token: string,
  input?: AiPlanRequest,
) {
  const controller = new AbortController();
  const timer = window.setTimeout(() => controller.abort(), 20000);
  try {
    const response = await fetch(AI_API_URL + path, {
      method: input ? "POST" : "GET",
      signal: controller.signal,
      headers: {
        ...(token ? { Authorization: `Bearer ${token}` } : {}),
        ...(input ? { "Content-Type": "application/json" } : {}),
      },
      ...(input ? { body: JSON.stringify(input) } : {}),
      credentials: "omit",
      cache: "no-store",
    });
    if (!response.ok) {
      const descriptions: Record<number, string> = {
        400: "파일 경로나 인증정보를 빼고 지원하는 편집을 요청해 주세요.",
        401: "로컬 AI 서버의 앱 연결 토큰을 확인해 주세요. OpenAI API 키를 입력하지 마세요.",
        403: "이 웹 주소가 로컬 AI 서버의 허용 사이트와 같은지 확인해 주세요.",
        404: "이 서버에 요청 기록이 없습니다. 자동으로 새 요청을 만들지 않았습니다.",
        409: "다른 내용에 같은 요청 ID를 사용할 수 없습니다.",
        429: "AI 요청 또는 비용 보호 한도에 도달했습니다.",
        503: "AI 서버에 공급자 키와 지원 모델을 설정해야 합니다.",
      };
      throw new Error(
        descriptions[response.status] ?? "AI 서버 요청을 완료하지 못했습니다.",
      );
    }
    return aiPlanResponseSchema.parse(await response.json());
  } catch (error) {
    if (
      error instanceof Error &&
      error.name !== "TypeError" &&
      error.name !== "AbortError" &&
      error.name !== "ZodError"
    )
      throw error;
    throw new Error(
      "AI 연결 결과를 확인하지 못했습니다. 같은 요청 상태를 확인하면 추가 호출 없이 이어갈 수 있어요.",
    );
  } finally {
    window.clearTimeout(timer);
  }
}

export async function aiHealth() {
  const response = await fetch(AI_API_URL + "/health", {
    signal: AbortSignal.timeout(3000),
    credentials: "omit",
    cache: "no-store",
  });
  if (!response.ok)
    throw new Error("AI 서버의 허용 사이트 설정을 확인해 주세요.");
  const result: unknown = await response.json();
  if (
    !result ||
    typeof result !== "object" ||
    !("configured" in result) ||
    typeof result.configured !== "boolean"
  )
    throw new Error("AI 서버 상태를 읽지 못했습니다.");
  return result.configured;
}
