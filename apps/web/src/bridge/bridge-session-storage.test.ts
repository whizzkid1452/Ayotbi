import { describe, expect, test, vi } from "vitest";
import {
  BridgeStorageError,
  createBridgeSessionStorage,
} from "./bridge-session-storage";

describe("브라우저 복구 정보 보존", () => {
  test.each(["{broken", '{"token":"invalid","pendingCommand":null}'])(
    "읽을 수 없는 원문은 삭제하거나 덮어쓰지 않는다: %s",
    (source) => {
      const setItem = vi.fn(),
        removeItem = vi.fn();
      const storage = createBridgeSessionStorage({
        getItem: () => source,
        setItem,
        removeItem,
      });
      expect(() => storage.read()).toThrow(BridgeStorageError);
      expect(setItem).not.toHaveBeenCalled();
      expect(removeItem).not.toHaveBeenCalled();
    },
  );

  test("브라우저 접근 및 quota 예외를 복구 실패로 알린다", () => {
    const storage = createBridgeSessionStorage({
      getItem: () => {
        throw new DOMException("blocked", "SecurityError");
      },
      setItem: () => {
        throw new DOMException("full", "QuotaExceededError");
      },
      removeItem: vi.fn(),
    });
    expect(() => storage.read()).toThrow(BridgeStorageError);
    expect(() => storage.write({ token: null, pendingCommand: null })).toThrow(
      BridgeStorageError,
    );
  });

  test.each([1, 2, 3] as const)(
    "이전 protocol%s의 지원 종료 operation과 추가 원문을 그대로 읽는다",
    (version) => {
      const pendingCommand = {
        protocolVersion: version,
        commandId: "past",
        expectedRevision: 0,
        operation: {
          type: "retired.operation",
          unknownValue: ["원문", { x: true }],
        },
        previousField: "보존",
      };
      const source = JSON.stringify({ token: "a".repeat(64), pendingCommand });
      const storage = createBridgeSessionStorage({
        getItem: () => source,
        setItem: vi.fn(),
        removeItem: vi.fn(),
      });
      expect(storage.read().pendingCommand).toEqual(pendingCommand);
    },
  );
});
