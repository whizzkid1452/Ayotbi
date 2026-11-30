import assert from "node:assert/strict";
import { createServer } from "node:http";
import { test } from "node:test";

import { createInterpreter } from "./edit-model.js";

test("Auto sends the Qwen JSON request and validates the returned intent", async () => {
  let received: unknown;
  const provider = createServer(async (request, response) => {
    const frames: Buffer[] = [];
    for await (const frame of request) frames.push(frame as Buffer);
    received = { url: request.url, payload: JSON.parse(Buffer.concat(frames).toString()) };

    response.setHeader("content-type", "application/json");
    response.end(JSON.stringify({ id: "test", object: "chat.completion", created: 1, model: "qwen-test",
      choices: [{ index: 0, finish_reason: "stop", message: { role: "assistant", content: JSON.stringify({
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
    const result = await interpret(text);
    assert.equal(result.operations[0]?.value, -3);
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
