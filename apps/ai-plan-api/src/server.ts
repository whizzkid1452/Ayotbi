import { createHash, timingSafeEqual } from "node:crypto";
import {
  createServer,
  type IncomingMessage,
  type ServerResponse,
} from "node:http";
import {
  AI_MAX_BODY_BYTES,
  AI_MODEL,
  aiPlanRequestSchema,
  type AiPlanRequest,
  type AiPlanResponse,
} from "@ayotbi/protocol/ai";
import { PlannerFailure } from "./openai-planner.ts";

export type AiApiConfig = {
  origin: string;
  appToken: string;
  apiKey: string;
  model: string;
  maximumRequests?: number;
  maximumBudgetUsd?: number;
};
export function aiConfigurationProblem(config: AiApiConfig) {
  if (
    !config.appToken ||
    config.appToken.length < 32 ||
    config.appToken.length > 128
  )
    return "APP_TOKEN_REQUIRED";
  if (!config.apiKey) return "PROVIDER_KEY_REQUIRED";
  if (config.model !== AI_MODEL) return "SUPPORTED_MODEL_REQUIRED";
  return "";
}
const hash = (text: string) => createHash("sha256").update(text).digest("hex");
function authorized(header: string | undefined, token: string) {
  const supplied = Buffer.from(header ?? "");
  const expected = Buffer.from(`Bearer ${token}`);
  return (
    token.length >= 32 &&
    supplied.length === expected.length &&
    timingSafeEqual(supplied, expected)
  );
}
async function readRequest(request: IncomingMessage) {
  const length = request.headers["content-length"];
  if (length && (!/^\d+$/.test(length) || Number(length) > AI_MAX_BODY_BYTES))
    throw new PlannerFailure("REQUEST_LIMIT", "요청 크기 한도를 넘었습니다.");
  if (
    request.headers["content-encoding"] ||
    !request.headers["content-type"]?.startsWith("application/json")
  )
    throw new PlannerFailure("INVALID_REQUEST", "JSON 편집 요청이 필요합니다.");
  const chunks: Buffer[] = [];
  let bytes = 0;
  for await (const chunk of request) {
    const buffer = Buffer.isBuffer(chunk)
      ? chunk
      : Buffer.from(chunk as string);
    bytes += buffer.byteLength;
    if (bytes > AI_MAX_BODY_BYTES)
      throw new PlannerFailure("REQUEST_LIMIT", "요청 크기 한도를 넘었습니다.");
    chunks.push(buffer);
  }
  try {
    return JSON.parse(Buffer.concat(chunks).toString("utf8")) as unknown;
  } catch {
    throw new PlannerFailure("INVALID_REQUEST", "편집 요청을 읽지 못했습니다.");
  }
}

export function createAiPlanServer({
  config,
  plan,
  log = () => {},
}: {
  config: AiApiConfig;
  plan: (request: AiPlanRequest) => Promise<AiPlanResponse>;
  log?: (event: {
    event: string;
    requestHash: string;
    code: string;
    inputTokens: number;
    outputTokens: number;
    estimatedUsd: number | null;
  }) => void;
}) {
  const parsedOrigin = new URL(config.origin);
  if (
    parsedOrigin.origin !== config.origin ||
    (parsedOrigin.protocol !== "https:" &&
      config.origin !== "http://localhost:5173")
  )
    throw new Error(
      "정확한 HTTPS 웹 Origin 또는 http://localhost:5173 설정이 필요합니다.",
    );
  const records = new Map<
    string,
    { digest: string; response: AiPlanResponse }
  >();
  const started: number[] = [];
  let spent = 0,
    reserved = 0;
  const maximumRequests = config.maximumRequests ?? 100;
  const maximumBudget = config.maximumBudgetUsd ?? 1;
  const reservation = 0.1;
  function send(response: ServerResponse, status: number, value: unknown) {
    if (response.destroyed || response.writableEnded) return;
    response.writeHead(status, {
      "Content-Type": "application/json; charset=utf-8",
      "Cache-Control": "no-store",
    });
    response.end(status === 204 ? "" : JSON.stringify(value));
  }
  const server = createServer(
    { maxHeaderSize: 8192, requestTimeout: 10000, headersTimeout: 5000 },
    async (request, response) => {
      const address = server.address();
      const host =
        typeof address === "object" && address
          ? `127.0.0.1:${address.port}`
          : "";
      if (
        request.socket.remoteAddress !== "127.0.0.1" ||
        request.headers.host !== host ||
        request.headers.origin !== config.origin
      ) {
        send(response, 403, {
          code: "ORIGIN_DENIED",
          message: "허용하지 않은 연결입니다.",
        });
        return;
      }
      response.setHeader("Access-Control-Allow-Origin", config.origin);
      response.setHeader("Vary", "Origin");
      response.setHeader(
        "Access-Control-Allow-Headers",
        "Authorization, Content-Type",
      );
      response.setHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
      if (request.method === "OPTIONS") {
        send(response, 204, null);
        return;
      }
      if (request.method === "GET" && request.url === "/health") {
        const problem = aiConfigurationProblem(config);
        send(response, 200, {
          configured: !problem,
          code: problem,
          model: config.model === AI_MODEL ? AI_MODEL : "",
          evaluationLimits: {
            maximumRequests,
            maximumBudgetUsd: maximumBudget,
            perRequestReservationUsd: reservation,
          },
        });
        return;
      }
      if (!authorized(request.headers.authorization, config.appToken)) {
        send(response, 401, {
          code: "APP_AUTH_REQUIRED",
          message: "로컬 AI 서버 연결 토큰이 필요합니다.",
        });
        return;
      }
      const problem = aiConfigurationProblem(config);
      if (problem) {
        send(response, 503, {
          code: "NOT_CONFIGURED",
          message: "AI 서버의 키와 지원 모델 설정이 필요합니다.",
        });
        return;
      }
      if (request.method === "GET" && request.url?.startsWith("/plans/")) {
        const record = records.get(request.url.slice(7));
        if (!record) {
          send(response, 404, {
            code: "PLAN_UNKNOWN",
            message:
              "이 서버에 요청 기록이 없습니다. 자동으로 다시 요청하지 않았습니다.",
          });
          return;
        }
        send(
          response,
          record.response.status === "pending" ? 202 : 200,
          record.response,
        );
        return;
      }
      if (request.method !== "POST" || request.url !== "/plans") {
        send(response, 404, {
          code: "NOT_FOUND",
          message: "지원하지 않는 요청입니다.",
        });
        return;
      }
      try {
        const parsed = aiPlanRequestSchema.safeParse(
          await readRequest(request),
        );
        if (!parsed.success) {
          send(response, 400, {
            code: "INVALID_REQUEST",
            message: "지원하는 편집 맥락과 민감 정보가 없는 요청이 필요합니다.",
          });
          return;
        }
        const input = parsed.data;
        const digest = hash(JSON.stringify(input));
        const existing = records.get(input.requestId);
        if (existing) {
          if (existing.digest !== digest) {
            send(response, 409, {
              code: "REQUEST_ID_REUSED",
              message: "다른 내용에 같은 요청 ID를 사용할 수 없습니다.",
            });
            return;
          }
          send(
            response,
            existing.response.status === "pending" ? 202 : 200,
            existing.response,
          );
          return;
        }
        const now = Date.now();
        while (started.length && (started[0] ?? 0) < now - 60000)
          started.shift();
        if (
          started.length >= 10 ||
          records.size >= maximumRequests ||
          spent + reserved + reservation > maximumBudget
        ) {
          send(response, 429, {
            code: "AI_LIMIT",
            message: "로컬 AI 요청 또는 비용 보호 한도에 도달했습니다.",
          });
          return;
        }
        started.push(now);
        reserved += reservation;
        const record = {
          digest,
          response: {
            requestId: input.requestId,
            status: "pending",
            summary: "AI가 편집 계획을 준비하고 있어요.",
            question: "",
            plan: null,
            usage: null,
            code: "",
          } as AiPlanResponse,
        };
        records.set(input.requestId, record);
        try {
          record.response = await plan(input);
        } catch (error) {
          const failure =
            error instanceof PlannerFailure
              ? error
              : new PlannerFailure(
                  "PROVIDER_UNAVAILABLE",
                  "AI 요청을 완료하지 못했습니다.",
                );
          record.response = {
            requestId: input.requestId,
            status: "failed",
            summary: failure.message,
            question: "",
            plan: null,
            usage: failure.usage,
            code: failure.code,
          };
        } finally {
          reserved -= reservation;
          spent += record.response.usage?.estimatedUsd ?? reservation;
        }
        const usage = record.response.usage;
        log({
          event: "plan_complete",
          requestHash: hash(input.requestId).slice(0, 16),
          code: record.response.code,
          inputTokens: usage?.inputTokens ?? 0,
          outputTokens: usage?.outputTokens ?? 0,
          estimatedUsd: usage?.estimatedUsd ?? null,
        });
        send(response, 200, record.response);
      } catch (error) {
        const failure =
          error instanceof PlannerFailure
            ? error
            : new PlannerFailure(
                "INVALID_REQUEST",
                "편집 요청을 읽지 못했습니다.",
              );
        send(response, failure.code === "REQUEST_LIMIT" ? 413 : 400, {
          code: failure.code,
          message: failure.message,
        });
      }
    },
  );
  server.maxConnections = 16;
  return server;
}
