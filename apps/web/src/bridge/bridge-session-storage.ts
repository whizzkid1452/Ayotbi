import { z } from "zod";
import { bridgeCommandSchema } from "@ayotbi/protocol";

const STORAGE_KEY = "ayotbi.phase0.session.v1";
const storedCommandSchema = z.union([
  bridgeCommandSchema,
  bridgeCommandSchema.extend({ protocolVersion: z.literal(1) }),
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
        return { token: null, pendingCommand: null };
      }
    },
    write(session: StoredBridgeSession) {
      storage.setItem(STORAGE_KEY, JSON.stringify(session));
    },
    clear() {
      storage.removeItem(STORAGE_KEY);
    },
  };
}

export type BridgeSessionStorage = ReturnType<
  typeof createBridgeSessionStorage
>;
