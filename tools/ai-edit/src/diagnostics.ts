import { AsyncLocalStorage } from "node:async_hooks";
import { randomUUID } from "node:crypto";
import { ZodError } from "zod";

type Fields = {
  task_id?: string;
  provider?: string;
  model?: string;
  timeout_ms?: number;
  http_status?: number;
  input_tokens?: number;
  output_tokens?: number;
  finish_reason?: string;
  server_request_id?: string;
  result_kind?: string;
  method?: string;
  operation?: string;
  attempt?: number;
  gain_before_db?: number;
  gain_after_db?: number;
  revision?: string;
};
const controlErrors = new Set([
  "session_unavailable", "connection_lost", "invalid_response", "edit_rejected", "task_busy", "task_changed",
  "wrong_generation", "stale_revision", "preview_required", "outcome_unknown", "unknown_request",
  "request_id_conflict", "invalid_target", "no_change",
]);

type Outcome = "ok" | "error" | "cancelled" | "unknown";
type Scope = { emit: (record: object) => void; spanId?: string };

const scopes = new AsyncLocalStorage<Scope>();

export function withDiagnostics<T>(emit: (record: object) => void, run: () => T): T {
  return scopes.run({ emit }, run);
}

export function diagnosticEvent(stage: string, fields: Fields = {}, outcome: Outcome = "ok", errorCode?: string) {
  const scope = scopes.getStore();
  scope?.emit({
    stage, phase: "end", span_id: randomUUID(), parent_span_id: scope.spanId, outcome, error_code: errorCode, ...fields,
  });
}

export function diagnosticError(error: unknown) {
  const failure = error instanceof Error ? error : undefined;
  const status = failure && "status" in failure && typeof failure.status === "number" ? failure.status : undefined;
  const code = failure && "code" in failure ? failure.code : undefined;
  const timedOut = failure?.name === "APIConnectionTimeoutError" || failure?.name === "TimeoutError"
    || failure?.constructor.name === "APIConnectionTimeoutError" || code === "ETIMEDOUT";
  if (timedOut) return { error_code: "timeout" };
  if (failure?.name === "AbortError") return { error_code: "aborted" };
  if (status !== undefined) return { error_code: "http_error", http_status: status };
  if (failure instanceof SyntaxError) return { error_code: "invalid_json" };
  if (failure instanceof ZodError) return { error_code: "invalid_schema" };
  if (typeof code === "string" && controlErrors.has(code)) return { error_code: code };
  if (failure?.name === "APIConnectionError" || failure?.constructor.name === "APIConnectionError"
      || failure?.name === "TypeError") return { error_code: "connection_failed" };

  return { error_code: "operation_failed" };
}

export async function diagnosticSpan<T>({
  stage, fields, run, summarize,
}: {
  stage: string;
  fields?: Fields;
  run: () => T | Promise<T>;
  summarize?: (value: T) => Fields;
}): Promise<T> {
  const scope = scopes.getStore();
  if (!scope) return run();

  const spanId = randomUUID();
  const started = performance.now();
  const base = { stage, span_id: spanId, parent_span_id: scope.spanId, ...fields };
  scope.emit({ ...base, phase: "start" });
  try {
    const value = await scopes.run({ ...scope, spanId }, run);
    scope.emit({ ...base, phase: "end", outcome: "ok", duration_ms: performance.now() - started, ...summarize?.(value) });
    return value;
  } catch (error) {
    scope.emit({
      ...base, phase: "end", outcome: "error", duration_ms: performance.now() - started, ...diagnosticError(error),
    });
    throw error;
  }
}
