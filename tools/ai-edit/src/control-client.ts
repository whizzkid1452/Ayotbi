import { spawn } from "node:child_process";
import { createInterface } from "node:readline";
import { z } from "zod";

export class ControlError extends Error {
  constructor(readonly code: string, message: string) {
    super(message);
  }
}

export type ControlCall = (method: string, params: object) => Promise<unknown>;

export const controlFailure = z.object({
  ok: z.literal(false),
  code: z.string().optional(),
  message: z.string().optional(),
  errors: z.array(z.object({ code: z.string(), message: z.string() })).optional(),
});

const responseEnvelope = z.object({
  id: z.literal(1).nullable(),
  result: z.unknown().optional(),
  error: z.object({ code: z.string(), message: z.string() }).optional(),
});

export async function withControl<T>({
  executable, session, run,
}: {
  executable: string;
  session: string;
  run: (call: ControlCall) => Promise<T>;
}): Promise<T> {
  const env = { ...process.env };
  delete env.OPENAI_API_KEY;
  delete env.ANTHROPIC_API_KEY;
  delete env.DASHSCOPE_API_KEY;

  const child = spawn(executable, ["--session", session, "bridge", "--stdio"], {
    env,
    stdio: ["pipe", "pipe", "ignore"],
  });
  const lines = createInterface({ input: child.stdout, crlfDelay: Infinity });
  const responses = lines[Symbol.asyncIterator]();
  const unavailable = new ControlError("session_unavailable", "어엿비 제어 연결을 열 수 없습니다.");
  const disconnected = new ControlError("connection_lost", "어엿비 제어 연결이 끊겼습니다.");
  let exitError: ControlError | undefined;
  let rejectPending: ((error: ControlError) => void) | undefined;

  child.once("error", () => {
    exitError = unavailable;
    rejectPending?.(unavailable);
  });
  child.once("close", () => {
    exitError ??= disconnected;
    rejectPending?.(exitError);
  });
  child.stdin.on("error", () => {
    exitError ??= disconnected;
    rejectPending?.(exitError);
  });

  const call: ControlCall = async (method, params) => {
    if (exitError) throw exitError;

    const response = await new Promise<IteratorResult<string>>((resolve, reject) => {
      rejectPending = reject;
      child.stdin.write(JSON.stringify({ id: 1, method, params }) + "\n");
      void responses.next().then(resolve, reject);
    }).finally(() => { rejectPending = undefined; });

    if (response.done) throw disconnected;

    let envelope;
    try {
      envelope = responseEnvelope.parse(JSON.parse(response.value));
    } catch {
      throw new ControlError("invalid_response", "어엿비 제어 응답을 읽을 수 없습니다.");
    }
    if (envelope.error) throw new ControlError(envelope.error.code, envelope.error.message);
    if (envelope.id !== 1 || envelope.result === undefined)
      throw new ControlError("invalid_response", "어엿비 제어 응답을 읽을 수 없습니다.");

    const failure = controlFailure.safeParse(envelope.result);
    if (failure.success) {
      const detail = failure.data.errors?.[0];
      throw new ControlError(failure.data.code ?? detail?.code ?? "edit_rejected",
        failure.data.message ?? detail?.message ?? "어엿비에서 편집 요청을 거절했습니다.");
    }

    return envelope.result;
  };

  try {
    return await run(call);
  } finally {
    child.stdin.end();
    lines.close();
  }
}
