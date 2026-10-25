import { PROTOCOL_VERSION } from "@ayotbi/protocol";
import { afterEach, expect, test, vi } from "vitest";
import { createBridgeRemotes } from "./bridge-remotes";

afterEach(() => vi.restoreAllMocks());

test.each(["stop", "result", "snapshot"] as const)(
  "안전 정지의 %s 요청은 6초 중단 신호를 사용하고 자동 재전송하지 않는다",
  async (kind) => {
    const abort = new AbortController();
    const timeout = vi
      .spyOn(AbortSignal, "timeout")
      .mockReturnValue(abort.signal);
    const fetchRequest = vi.fn<typeof fetch>(
      async (_url, options) =>
        new Promise<Response>((_resolve, reject) => {
          options?.signal?.addEventListener(
            "abort",
            () => reject(new DOMException("timed out", "TimeoutError")),
            { once: true },
          );
        }),
    );
    const remote = createBridgeRemotes({ fetchRequest });
    const request =
      kind === "stop"
        ? remote.applyCommand({
            token: "a".repeat(64),
            command: {
              protocolVersion: PROTOCOL_VERSION,
              projectId: "bridge-" + "a".repeat(32),
              commandId: "stop-timeout",
              expectedRevision: 0,
              operation: { type: "transport.stop" },
            },
          })
        : kind === "result"
          ? remote.readCommandResult({
              token: "a".repeat(64),
              commandId: "stop-timeout",
            })
          : remote.readSnapshot({ token: "a".repeat(64) });
    const rejection = expect(request).rejects.toThrow("timed out");
    expect(timeout).toHaveBeenCalledWith(6000);
    expect(fetchRequest).toHaveBeenCalledTimes(1);
    expect(fetchRequest).toHaveBeenCalledWith(
      expect.any(String),
      expect.objectContaining({
        signal: abort.signal,
        credentials: "omit",
        cache: "no-store",
      }),
    );
    abort.abort();
    await rejection;
    expect(fetchRequest).toHaveBeenCalledTimes(1);
  },
);
