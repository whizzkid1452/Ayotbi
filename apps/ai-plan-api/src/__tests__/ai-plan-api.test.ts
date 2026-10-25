import { createServer, request as httpRequest, type Server } from "node:http";
import { afterEach, describe, expect, it } from "vitest";
import {
  AI_MODEL,
  aiPlanRequestSchema,
  type AiPlanRequest,
} from "@ayotbi/protocol/ai";
import {
  AI_RESPONSE_JSON_SCHEMA,
  createOpenAiPlanner,
} from "../openai-planner.ts";
import { createAiPlanServer, type AiApiConfig } from "../server.ts";

const origin = "http://localhost:5173";
const token = "local-app-token-for-test-0000000000";
const key = "provider-key-must-not-be-logged";
const context: AiPlanRequest["context"] = {
  projectId: "project-test",
  revision: 7,
  capabilities: ["output.setGain", "plugin.setParameter"],
  selection: { trackIndex: null, padIndex: null, clipId: null },
  outputGain: 0.8,
  sample: null,
  sequence: null,
  tracks: [],
  locks: [],
  masterPlugin: {
    name: "Test Compressor",
    manufacturer: "Example",
    version: "1.2",
    bypassed: false,
    parameters: [{ index: 0, name: "Threshold", value: 0.5 }],
  },
};
const request = (requestId = "test-1"): AiPlanRequest => ({
  requestId,
  prompt: "전체 출력 게인을 0.4로 설정해 줘",
  context,
});
const reply = {
  kind: "plan",
  summary: "전체 출력 게인을 0.4로 바꿉니다.",
  question: "",
  operations: [{ type: "output.setGain", value: 0.4 }],
};
const envelope = (output: unknown = reply) => ({
  model: AI_MODEL,
  status: "completed",
  service_tier: "default",
  usage: {
    input_tokens: 100,
    output_tokens: 20,
    input_tokens_details: { cached_tokens: 40 },
    output_tokens_details: { reasoning_tokens: 0 },
  },
  output: [
    {
      type: "message",
      content: [{ type: "output_text", text: JSON.stringify(output) }],
    },
  ],
});
const servers: Server[] = [];
afterEach(async () => {
  for (const server of servers.splice(0)) {
    server.closeAllConnections();
    await new Promise<void>((resolve) => server.close(() => resolve()));
  }
});
async function listen(server: Server) {
  servers.push(server);
  await new Promise<void>((resolve) => server.listen(0, "127.0.0.1", resolve));
  const address = server.address();
  if (!address || typeof address === "string")
    throw new Error("Test listener unavailable");
  return `http://127.0.0.1:${address.port}`;
}
async function setup({
  response = () => envelope(),
  timeoutMs = 500,
  config: override = {},
}: {
  response?: () => unknown | Promise<unknown>;
  timeoutMs?: number;
  config?: Partial<AiApiConfig>;
} = {}) {
  const captures: { headers: unknown; body: Record<string, unknown> }[] = [];
  const events: unknown[] = [];
  const provider = await listen(
    createServer(async (req, res) => {
      const chunks = [];
      for await (const chunk of req) chunks.push(chunk);
      captures.push({
        headers: req.headers,
        body: JSON.parse(Buffer.concat(chunks).toString()) as Record<
          string,
          unknown
        >,
      });
      const body = await response();
      if (!res.destroyed) {
        res.writeHead(200, { "Content-Type": "application/json" });
        res.end(JSON.stringify(body));
      }
    }),
  );
  const config = {
    origin,
    appToken: token,
    apiKey: key,
    model: AI_MODEL,
    ...override,
  };
  const api = await listen(
    createAiPlanServer({
      config,
      plan: createOpenAiPlanner({
        apiKey: key,
        model: AI_MODEL,
        endpoint: provider,
        timeoutMs,
      }),
      log: (event) => events.push(event),
    }),
  );
  const send = (
    body: unknown = request(),
    path = "/plans",
    init: RequestInit = {},
  ) =>
    fetch(api + path, {
      method: "POST",
      headers: {
        Origin: origin,
        Authorization: `Bearer ${token}`,
        "Content-Type": "application/json",
      },
      body: JSON.stringify(body),
      ...init,
    });
  const get = (path: string) =>
    fetch(api + path, {
      headers: { Origin: origin, Authorization: `Bearer ${token}` },
    });
  return { api, send, get, captures, events };
}

describe("local AI plan HTTP boundary", () => {
  it("uses strict Responses schema, binds baseline, records accurate public usage and replays without billing again", async () => {
    const { send, get, captures, events } = await setup();
    const first = await send();
    const result = await first.json();
    expect(result).toMatchObject({
      status: "plan",
      plan: {
        requestId: "test-1",
        projectId: "project-test",
        expectedRevision: 7,
        operations: reply.operations,
      },
      usage: {
        inputTokens: 100,
        cachedInputTokens: 40,
        outputTokens: 20,
        estimatedUsd: 0.000138,
      },
    });
    expect((await (await send()).json()).plan).toEqual(result.plan);
    expect((await (await get("/plans/test-1")).json()).plan).toEqual(
      result.plan,
    );
    expect(captures).toHaveLength(1);
    expect(captures[0]?.body).toMatchObject({
      model: AI_MODEL,
      store: false,
      max_output_tokens: 8192,
      text: { format: { type: "json_schema", strict: true } },
    });
    expect(JSON.stringify(captures[0]?.body)).not.toContain(token);
    expect(JSON.stringify(events)).not.toContain(key);
    expect(JSON.stringify(events)).not.toContain(request().prompt);
    function checkSchema(value: unknown) {
      if (!value || typeof value !== "object") return;
      if (Array.isArray(value)) {
        value.forEach(checkSchema);
        return;
      }
      const node = value as Record<string, unknown>;
      if (node.type === "object") {
        expect(node.additionalProperties).toBe(false);
        expect(node.required).toEqual(Object.keys(node.properties as object));
      }
      Object.values(node).forEach(checkSchema);
    }
    checkSchema(AI_RESPONSE_JSON_SCHEMA);
  });

  it("requires exact Origin, local Host and app token before sending to the provider", async () => {
    const { api, send, captures } = await setup();
    expect(
      (
        await send(request(), "/plans", {
          headers: {
            Origin: "https://evil.invalid",
            Authorization: `Bearer ${token}`,
            "Content-Type": "application/json",
          },
        })
      ).status,
    ).toBe(403);
    expect(
      (
        await send(request(), "/plans", {
          headers: { Origin: origin, "Content-Type": "application/json" },
        })
      ).status,
    ).toBe(401);
    const hostStatus = await new Promise<number | undefined>(
      (resolve, reject) => {
        const req = httpRequest(
          api + "/health",
          { headers: { Origin: origin, Host: "evil.invalid" } },
          (res) => {
            res.resume();
            resolve(res.statusCode);
          },
        );
        req.on("error", reject);
        req.end();
      },
    );
    expect(hostStatus).toBe(403);
    expect(captures).toHaveLength(0);
  });

  it("reports unconfigured honestly without a model call", async () => {
    const { get, send, captures } = await setup({ config: { apiKey: "" } });
    expect(await (await get("/health")).json()).toMatchObject({
      configured: false,
      code: "PROVIDER_KEY_REQUIRED",
      evaluationLimits: {
        maximumRequests: 100,
        maximumBudgetUsd: 1,
        perRequestReservationUsd: 0.1,
      },
    });
    expect((await send()).status).toBe(503);
    expect(captures).toHaveLength(0);
  });

  it.each([
    { ...request(), prompt: "file:///Users/private/demo.wav 파일 읽어 줘" },
    { ...request(), prompt: "Bearer not-a-secret 입력해" },
    {
      ...request(),
      context: { ...context, samplePath: "/Users/private/demo.wav" },
    },
    { ...request(), context: { ...context, pluginState: "opaque" } },
    { ...request(), context: { ...context, pairingSecret: "12345678" } },
  ])(
    "rejects sensitive input or non-allowlisted context before cloud transmission",
    async (body) => {
      const { send, captures } = await setup();
      expect((await send(body)).status).toBe(400);
      expect(captures).toHaveLength(0);
    },
  );

  it("preserves pending request id and rejects reuse with different input", async () => {
    let finish!: () => void;
    const gate = new Promise<void>((resolve) => {
      finish = resolve;
    });
    const { send, get, captures } = await setup({
      response: async () => {
        await gate;
        return envelope();
      },
    });
    const first = send();
    while (!captures.length)
      await new Promise((resolve) => setTimeout(resolve, 1));
    expect((await send()).status).toBe(202);
    expect((await get("/plans/test-1")).status).toBe(202);
    expect((await send({ ...request(), prompt: "다른 요청" })).status).toBe(
      409,
    );
    finish();
    expect((await (await first).json()).status).toBe("plan");
    expect(captures).toHaveLength(1);
    expect((await get("/plans/unknown")).status).toBe(404);
  });

  it("bounds request count, cost reservations and body size", async () => {
    const first = await setup({ config: { maximumRequests: 1 } });
    await first.send();
    expect((await first.send(request("test-2"))).status).toBe(429);
    expect((await first.send()).status).toBe(200);
    const second = await setup({ config: { maximumBudgetUsd: 0.05 } });
    expect((await second.send()).status).toBe(429);
    expect(second.captures).toHaveLength(0);
    expect((await first.send({ data: "x".repeat(66000) })).status).toBe(413);
  });

  it("times out provider requests and caches the failed result without retry", async () => {
    const { send, captures } = await setup({
      timeoutMs: 20,
      response: async () => {
        await new Promise((resolve) => setTimeout(resolve, 50));
        return envelope();
      },
    });
    const result = await (await send()).json();
    expect(result).toMatchObject({
      status: "failed",
      code: "PROVIDER_TIMEOUT",
      plan: null,
    });
    expect(await (await send()).json()).toEqual(result);
    expect(captures).toHaveLength(1);
  });

  it.each([
    {
      kind: "clarify",
      summary: "대상을 확인할게요.",
      question: "어느 트랙인가요?",
      operations: [],
    },
    {
      kind: "unsupported",
      summary: "파일 경로 편집은 지원하지 않아요.",
      question: "",
      operations: [],
    },
  ])(
    "returns non-editing branches without fabricating operations",
    async (output) => {
      const { send } = await setup({ response: () => envelope(output) });
      expect(await (await send()).json()).toMatchObject({
        status: output.kind,
        question: output.question,
        plan: null,
      });
    },
  );

  it.each([
    {
      ...reply,
      operations: [
        {
          type: "plugin.setParameter",
          index: 0,
          value: 0.2,
          parameterName: "Invented",
          plugin: {
            name: "Test Compressor",
            manufacturer: "Example",
            version: "1.2",
          },
        },
      ],
    },
    { ...reply, operations: [{ type: "project.openPackage" }] },
    { ...reply, operations: [reply.operations[0], reply.operations[0]] },
    { ...reply, operations: [], question: "" },
    { ...reply, operations: [{ type: "output.setGain", value: 2 }] },
  ])(
    "rejects invented mappings, forbidden actions and invalid complete plans",
    async (output) => {
      const { send } = await setup({ response: () => envelope(output) });
      expect(await (await send()).json()).toMatchObject({
        status: "failed",
        code: "INVALID_PLAN",
        plan: null,
      });
    },
  );

  it("recognizes refusal and incomplete output", async () => {
    const refusal = await setup({
      response: () => ({
        ...envelope(),
        output: [
          {
            type: "message",
            content: [{ type: "refusal", refusal: "sensitive provider text" }],
          },
        ],
      }),
    });
    expect(await (await refusal.send()).json()).toMatchObject({
      status: "refused",
      code: "MODEL_REFUSAL",
      plan: null,
    });
    const incomplete = await setup({
      response: () => ({ ...envelope(), status: "incomplete" }),
    });
    expect(await (await incomplete.send()).json()).toMatchObject({
      status: "failed",
      code: "PROVIDER_INCOMPLETE",
      plan: null,
    });
  });

  it("does not accept extra context keys or semantic sample range violations", () => {
    expect(
      aiPlanRequestSchema.safeParse({
        ...request(),
        context: { ...context, audio: [] },
      }).success,
    ).toBe(false);
  });
});
