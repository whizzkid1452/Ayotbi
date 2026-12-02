import assert from "node:assert/strict";
import { createServer } from "node:http";
import { test } from "node:test";

import { withDiagnostics } from "./diagnostics.js";
import { createInterpreter } from "./edit-model.js";

test("Auto sends the Qwen JSON request and validates the returned intent", async () => {
  let received: unknown;
  let responseContent: string | undefined;
  const provider = createServer(async (request, response) => {
    const frames: Buffer[] = [];
    for await (const frame of request) frames.push(frame as Buffer);
    received = { url: request.url, payload: JSON.parse(Buffer.concat(frames).toString()) };

    response.setHeader("content-type", "application/json");
    response.end(JSON.stringify({ id: "test", object: "chat.completion", created: 1, model: "qwen-test",
      choices: [{ index: 0, finish_reason: "stop", message: { role: "assistant", content: responseContent ?? JSON.stringify({
        kind: "operations", message: "", operations: [{
          action: "adjust_gain", target: "track", reference: "selected", name: null, value: -3,
        }],
      }) } }] }));
  });
  const address = await new Promise<{ port: number }>((resolve) => provider.listen(0, "127.0.0.1", () => {
    const bound = provider.address();
    assert.ok(bound && typeof bound === "object");
    resolve(bound);
  }));
  const config = { DASHSCOPE_API_KEY: "test-key", AYOTBI_ASSIST_QWEN_MODEL: "qwen-test",
    AYOTBI_ASSIST_QWEN_BASE_URL: `http://127.0.0.1:${address.port}/v1` };
  const previous = Object.fromEntries(Object.keys(config).map((name) => [name, process.env[name]]));
  Object.assign(process.env, config);

  try {
    const interpret = await createInterpreter("auto");
    const text = "선택한 트랙을 3dB 낮춰줘";
    const events: object[] = [];
    const result = await withDiagnostics((event) => events.push(event), () => interpret(text));
    assert.equal(result.operations[0]?.value, -3);
    assert.ok(events.some((event) => "stage" in event && event.stage === "model_request"
      && "outcome" in event && event.outcome === "ok"));
    assert.ok(events.some((event) => "stage" in event && event.stage === "model_validation"
      && "outcome" in event && event.outcome === "ok"));

    responseContent = "invalid response body that must stay private";
    await assert.rejects(() => withDiagnostics((event) => events.push(event), () => interpret(text)), SyntaxError);
    assert.ok(events.some((event) => "error_code" in event && event.error_code === "invalid_json"));
    assert.ok(!JSON.stringify(events).includes(responseContent));
    assert.ok(!JSON.stringify(events).includes(text));
    assert.partialDeepStrictEqual(received, { url: "/v1/chat/completions", payload: {
      model: "qwen-test", response_format: { type: "json_object" }, enable_thinking: false,
    } });
  } finally {
    for (const [name, value] of Object.entries(previous)) {
      if (value === undefined) delete process.env[name];
      else process.env[name] = value;
    }
    provider.close();
  }
});

test("hosted Auto sends only the instruction with the native session and handles the quota", async () => {
  const token = "a".repeat(43);
  const expectedText = "보컬을 3dB 내려줘";
  const serverRequestId = "x".repeat(43);
  const received: Array<{ url: string | undefined; authorization: string | undefined; body: unknown }> = [];
  const server = createServer(async (request, response) => {
    const frames: Buffer[] = [];
    for await (const frame of request) frames.push(frame as Buffer);
    received.push({ url: request.url, authorization: request.headers.authorization, body: JSON.parse(Buffer.concat(frames).toString()) });
    response.setHeader("content-type", "application/json");
    response.setHeader("X-Request-ID", serverRequestId);
    if (received.length === 2) {
      response.writeHead(429).end(JSON.stringify({ error: "assistant_daily_limit" }));
      return;
    }

    response.end(JSON.stringify({ intent: { kind: "operations", message: "", operations: [
      { action: "adjust_gain", target: "track", reference: "named", name: "보컬", value: -3 },
    ] } }));
  });
  const port = await new Promise<number>((resolve) => server.listen(0, "127.0.0.1", () => {
    const address = server.address();
    assert.ok(address && typeof address === "object");
    resolve(address.port);
  }));
  const previousKey = process.env.DASHSCOPE_API_KEY;
  delete process.env.DASHSCOPE_API_KEY;

  try {
    const interpret = await createInterpreter("auto", async () => ({ origin: `http://127.0.0.1:${port}`, token }));
    const events: object[] = [];
    const interpretWithDiagnostics = () => withDiagnostics((event) => events.push(event), () => interpret(expectedText));
    assert.equal((await interpretWithDiagnostics()).operations[0]?.value, -3);
    assert.deepEqual(received[0], { url: "/v1/assistant/interpret", authorization: `Bearer ${token}`, body: { text: expectedText } });
    await assert.rejects(interpretWithDiagnostics, /오늘 사용할 수 있는 Qwen 요청/);
    assert.equal(events.filter((event) => "server_request_id" in event && event.server_request_id === serverRequestId).length, 2);
    assert.ok(events.some((event) => "stage" in event && event.stage === "hosted_response"
      && "http_status" in event && event.http_status === 429));
  } finally {
    if (previousKey !== undefined) process.env.DASHSCOPE_API_KEY = previousKey;
    server.close();
  }
});
