import { z } from "zod";
import {
  BRIDGE_URL,
  PROTOCOL_VERSION,
  bridgeSnapshotSchema,
  commandResultSchema,
  type BridgeCommand,
} from "@ayotbi/protocol";

export class BridgeRequestError extends Error {
  constructor(
    readonly status: number,
    readonly code: string,
    message: string,
  ) {
    super(message);
  }
}

const pairResultSchema = z.object({
  protocolVersion: z.literal(PROTOCOL_VERSION),
  token: z.string().regex(/^[a-f0-9]{64}$/),
  expiresInSeconds: z.number().positive(),
});

export function createBridgeRemotes({
  fetchRequest = fetch,
}: { fetchRequest?: typeof fetch } = {}) {
  async function request({
    path,
    token,
    body,
  }: {
    path: string;
    token?: string;
    body?: unknown;
  }): Promise<unknown> {
    const response = await fetchRequest(`${BRIDGE_URL}${path}`, {
      method: body === undefined ? "GET" : "POST",
      headers: {
        ...(body === undefined ? {} : { "Content-Type": "application/json" }),
        ...(token ? { Authorization: `Bearer ${token}` } : {}),
      },
      body: body === undefined ? undefined : JSON.stringify(body),
      signal: AbortSignal.timeout(6000),
      credentials: "omit",
      cache: "no-store",
      referrerPolicy: "no-referrer",
    });
    const result: unknown = await response.json();
    if (!response.ok) {
      const error = z
        .object({ code: z.string(), message: z.string() })
        .safeParse(result);
      throw new BridgeRequestError(
        response.status,
        error.success ? error.data.code : "REQUEST_FAILED",
        error.success
          ? error.data.message
          : "브리지 요청을 처리하지 못했습니다.",
      );
    }
    return result;
  }

  return {
    async checkVersion() {
      const result = z
        .object({ protocolVersion: z.number() })
        .parse(await request({ path: "/health" }));
      if (result.protocolVersion !== PROTOCOL_VERSION)
        throw new BridgeRequestError(
          409,
          "VERSION_MISMATCH",
          "웹과 브리지 버전이 다릅니다. 같은 버전으로 업데이트해 주세요.",
        );
    },
    async pair({ code }: { code: string }) {
      return pairResultSchema.parse(
        await request({
          path: "/pair",
          body: { protocolVersion: PROTOCOL_VERSION, code },
        }),
      );
    },
    async readSnapshot({ token }: { token: string }) {
      return bridgeSnapshotSchema.parse(
        await request({ path: "/snapshot", token }),
      );
    },
    async applyCommand({
      token,
      command,
    }: {
      token: string;
      command: BridgeCommand;
    }) {
      return commandResultSchema.parse(
        await request({ path: "/commands", token, body: command }),
      );
    },
    async readCommandResult({
      token,
      commandId,
    }: {
      token: string;
      commandId: string;
    }) {
      return commandResultSchema.parse(
        await request({
          path: `/commands/${encodeURIComponent(commandId)}`,
          token,
        }),
      );
    },
  };
}

export type BridgeRemotes = ReturnType<typeof createBridgeRemotes>;
