import { z } from "zod";
import { bridgeCommandSchema } from "@ayotbi/protocol";

const STORAGE_KEY = "ayotbi.phase0.session.v1";
const storedCommandSchema = z.union([
  bridgeCommandSchema,
  // 과거 명령은 현재 operation 스키마로 변환하지 않고 조회할 원문을 보존한다.
  z
    .object({
      protocolVersion: z.union([z.literal(1), z.literal(2), z.literal(3)]),
      commandId: z.string().min(1).max(128),
      expectedRevision: z.number().int().min(0).max(Number.MAX_SAFE_INTEGER),
      operation: z.unknown(),
    })
    .passthrough(),
]);
export type StoredBridgeCommand = z.infer<typeof storedCommandSchema>;
const sessionSchema = z.object({
  token: z
    .string()
    .regex(/^[a-f0-9]{64}$/)
    .nullable(),
  pendingCommand: storedCommandSchema.nullable(),
});
export type StoredBridgeSession = {
  token: string | null;
  pendingCommand: StoredBridgeCommand | null;
};

export class BridgeStorageError extends Error {
  constructor() {
    super(
      "이 탭의 복구 정보를 읽거나 저장할 수 없습니다. 기존 정보를 보존하고 편집을 중단했습니다.",
    );
  }
}

export function createBridgeSessionStorage(
  storage: Pick<Storage, "getItem" | "setItem" | "removeItem">,
) {
  return {
    read(): StoredBridgeSession {
      try {
        const source = storage.getItem(STORAGE_KEY);
        if (!source) return { token: null, pendingCommand: null };
        return sessionSchema.parse(JSON.parse(source));
      } catch {
        throw new BridgeStorageError();
      }
    },
    write(session: StoredBridgeSession) {
      try {
        storage.setItem(STORAGE_KEY, JSON.stringify(session));
      } catch {
        throw new BridgeStorageError();
      }
    },
    clear() {
      storage.removeItem(STORAGE_KEY);
    },
  };
}

export type BridgeSessionStorage = ReturnType<
  typeof createBridgeSessionStorage
>;
