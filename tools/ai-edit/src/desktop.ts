import { readFileSync } from "node:fs";
import { parseArgs } from "node:util";

import { diagnosticError, diagnosticEvent, diagnosticSpan, withDiagnostics } from "./diagnostics.js";
import { type ControlCall, withControl } from "./control-client.js";
import { createInterpreter } from "./edit-model.js";
import { describeEditError } from "./edit-approval.js";
import { runEditTask, taskRequest } from "./edit-task.js";
import { TaskCheckpoint } from "./task-checkpoint.js";

async function main() {
  // The dedicated desktop worker keeps song context and graph checkpoints local.
  delete process.env.LANGSMITH_TRACING;
  delete process.env.LANGCHAIN_TRACING_V2;

  diagnosticEvent("worker_ready");
  const { values } = parseArgs({
    options: { control: { type: "string" }, session: { type: "string" }, "task-db": { type: "string" } },
  });
  const executable = values.control;
  const session = values.session;
  const database = values["task-db"];
  if (!executable || !session || !database)
    throw new Error("어엿비 제어 경로, 세션과 AI 작업 저장 경로가 필요합니다.");

  const request = taskRequest.parse(JSON.parse(readFileSync(0, "utf8")));
  const run = <T>(action: (call: ControlCall) => Promise<T>) => withControl({
    executable, session,
    run: (call) => action((method, params) => diagnosticSpan({
      stage: "control_rpc", fields: { method, operation: "section" in params && typeof params.section === "string" ? params.section : undefined },
      run: () => call(method, params),
    })),
  });
  const lookup: ControlCall = (method, params) => run((reconnected) => reconnected(method, params));

  const response = await run(async (call) => {
    const checkpoint = await diagnosticSpan({ stage: "checkpoint_open", run: () => new TaskCheckpoint(database) });
    try {
      return await runEditTask({
        request, call, lookup, checkpoint,
        interpreter: (model) => diagnosticSpan({
          stage: "model_setup", run: () => createInterpreter(model, () => call("assistant.hostedSession", {})),
        }),
      });
    } finally {
      checkpoint.close();
    }
  });
  console.log(JSON.stringify(response));
  diagnosticEvent("worker_response", { result_kind: response.kind });
}

async function run() {
  try {
    await main();
  } catch (error: unknown) {
    diagnosticEvent("worker_response", { result_kind: "error" }, "error", diagnosticError(error).error_code);
    console.log(JSON.stringify({ kind: "error", message: describeEditError(error) }));
  }
}

if (process.env.AYOTBI_ASSIST_DIAGNOSTICS === "1") {
  process.stderr.on("error", () => {});
  void withDiagnostics((record) => {
    const line = JSON.stringify(record);
    if (line.length <= 2048) process.stderr.write("ayotbi-diagnostic " + line + "\n");
  }, run);
} else {
  void run();
}
