import { describe, expect, test, vi } from "vitest";
import { PROTOCOL_VERSION, type BridgeSnapshot } from "@ayotbi/protocol";
import { createBridgeController } from "./bridge-controller";
import {
  BridgeRequestError,
  type BridgeRemotes,
} from "./remotes/bridge-remotes";
import {
  createBridgeSessionStorage,
  type BridgeSessionStorage,
} from "./bridge-session-storage";

const initialSnapshot: BridgeSnapshot = {
  protocolVersion: PROTOCOL_VERSION,
  projectId: "bridge-aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
  revision: 0,
  playing: false,
  outputGain: 0.2,
  sample: null,
  plugin: null,
  canUndo: false,
  canRedo: false,
  audioDevice: "device",
  lastError: "",
};

function createFixture() {
  let snapshot = initialSnapshot;
  const values = new Map<string, string>();
  const storage = createBridgeSessionStorage({
    getItem: (key) => values.get(key) ?? null,
    setItem: (key, value) => {
      values.set(key, value);
    },
    removeItem: (key) => {
      values.delete(key);
    },
  });
  const remotes: BridgeRemotes = {
    checkVersion: vi.fn(async () => {}),
    pair: vi.fn<BridgeRemotes["pair"]>(async () => ({
      token: "a".repeat(64),
      protocolVersion: PROTOCOL_VERSION,
      expiresInSeconds: 1800,
    })),
    readSnapshot: vi.fn(async () => snapshot),
    applyCommand: vi.fn(async ({ command }) => {
      snapshot = {
        ...snapshot,
        revision: snapshot.revision + 1,
        outputGain: 0.5,
      };
      return {
        commandId: command.commandId,
        status: "applied" as const,
        revision: snapshot.revision,
      };
    }),
    readCommandResult: vi.fn(async ({ commandId }) => ({
      commandId,
      status: "applied" as const,
      revision: 1,
    })),
  };
  const createController = (sessionStorage: BridgeSessionStorage = storage) =>
    createBridgeController({
      remotes,
      sessionStorage,
      createCommandId: () => "command-1",
    });
  return {
    remotes,
    storage,
    createController,
    setSnapshot: (next: BridgeSnapshot) => {
      snapshot = next;
    },
  };
}

describe("웹 브리지 제어와 복구", () => {
  test("후보 준비·취소의 같은 리비전을 유지하고 응답 유실 선택은 ID로만 복구한다", async () => {
    const fixture = createFixture();
    fixture.remotes.applyCommand = vi.fn(async ({ command }) => ({
      commandId: command.commandId,
      status: "applied" as const,
      revision: 0,
    }));
    const controller = fixture.createController();
    await controller.pair({ code: "12345678" });
    await controller.execute({
      type: "branch.generate",
      padIndex: 3,
      startBar: 6,
      barCount: 2,
      seed: 42,
    });
    expect(controller.getSnapshot().snapshot?.revision).toBe(0);
    await controller.execute({
      type: "branch.cancel",
      branchId: "local-branch",
    });
    expect(controller.getSnapshot().snapshot?.revision).toBe(0);
    fixture.remotes.applyCommand = vi.fn(async () => {
      throw new Error("lost response");
    });
    await controller.execute({
      type: "branch.select",
      branchId: "local-branch",
      candidateId: "a",
      recipe: {
        recipeVersion: 1,
        seed: 42,
        padIndex: 3,
        startBar: 6,
        barCount: 2,
        projectId: initialSnapshot.projectId,
        baselineRevision: 0,
      },
    });
    expect(controller.getSnapshot().pendingCommand).toMatchObject({
      operation: { type: "branch.select" },
    });
    fixture.setSnapshot({ ...initialSnapshot, revision: 1, canUndo: true });
    await controller.reconnect();
    expect(fixture.remotes.applyCommand).toHaveBeenCalledTimes(1);
    expect(fixture.remotes.readCommandResult).toHaveBeenCalledWith({
      token: "a".repeat(64),
      commandId: "command-1",
    });
    expect(controller.getSnapshot().snapshot?.revision).toBe(1);
    expect(controller.getSnapshot().pendingCommand).toBeNull();
  });

  test.each([1, 2, 3] as const)(
    "이전 v%s의 원문을 보존하고 현재 버전으로 재전송하지 않는다",
    async (version) => {
      const fixture = createFixture();
      const original = {
        protocolVersion: version,
        commandId: "legacy-unknown",
        expectedRevision: 0,
        operation: {
          type: "retired.operation",
          originalValues: { sample: [1, 2], text: "보존" },
        },
      };
      fixture.storage.write({
        token: "a".repeat(64),
        pendingCommand: original,
      });
      fixture.remotes.readCommandResult = vi.fn(async () => {
        throw new BridgeRequestError(404, "COMMAND_UNKNOWN", "기록 없음");
      });
      const controller = fixture.createController();
      await controller.reconnect();
      await controller.retryPending();
      expect(fixture.storage.read().pendingCommand).toEqual(original);
      expect(fixture.remotes.applyCommand).not.toHaveBeenCalled();
    },
  );
  test.each(["applied", "unknown"])(
    "이전 버전의 미완료 명령은 ID로만 조회하고 새 버전으로 재전송하지 않는다: %s",
    async (outcome) => {
      const fixture = createFixture();
      fixture.storage.write({
        token: "a".repeat(64),
        pendingCommand: {
          protocolVersion: 1,
          commandId: "legacy-command",
          expectedRevision: 0,
          operation: { type: "project.undo" },
        },
      });
      if (outcome === "unknown") {
        fixture.remotes.readCommandResult = vi.fn(async () => {
          throw new BridgeRequestError(
            404,
            "COMMAND_UNKNOWN",
            "완료 기록 없음",
          );
        });
      } else {
        fixture.remotes.readCommandResult = vi.fn(async () => ({
          commandId: "legacy-command",
          status: "applied" as const,
          revision: 1,
        }));
      }
      const controller = fixture.createController();
      await controller.reconnect();
      await controller.retryPending();
      expect(fixture.remotes.readCommandResult).toHaveBeenCalledWith({
        token: "a".repeat(64),
        commandId: "legacy-command",
      });
      expect(fixture.remotes.applyCommand).not.toHaveBeenCalled();
      if (outcome === "unknown") {
        expect(fixture.storage.read().pendingCommand?.commandId).toBe(
          "legacy-command",
        );
        expect(controller.getSnapshot().error).toContain("이전 버전");
      } else expect(fixture.storage.read().pendingCommand).toBeNull();
    },
  );
  test("변환 중인 ID를 재전송하지 않고 폴링한 완료 결과로 편집을 해제한다", async () => {
    const fixture = createFixture();
    fixture.remotes.applyCommand = vi.fn(async ({ command }) => ({
      commandId: command.commandId,
      status: "pending" as const,
      revision: 0,
    }));
    fixture.remotes.readCommandResult = vi.fn(async ({ commandId }) => ({
      commandId,
      status: "pending" as const,
      revision: 0,
    }));
    const controller = fixture.createController();
    await controller.pair({ code: "12345678" });
    await controller.execute({ type: "output.setGain", value: 0.5 });
    expect(controller.getSnapshot().status).toBe("connected");
    await controller.poll();
    expect(controller.getSnapshot().pendingCommand?.commandId).toBe(
      "command-1",
    );
    fixture.remotes.readCommandResult = vi.fn(async ({ commandId }) => ({
      commandId,
      status: "applied" as const,
      revision: 1,
    }));
    fixture.setSnapshot({ ...initialSnapshot, revision: 1 });
    await controller.poll();
    expect(controller.getSnapshot().pendingCommand).toBeNull();
    expect(controller.getSnapshot().snapshot?.revision).toBe(1);
    expect(fixture.remotes.applyCommand).toHaveBeenCalledTimes(1);
  });

  test("변환 실패는 완료 성공으로 표시하지 않고 같은 ID의 보류를 해제한다", async () => {
    const fixture = createFixture();
    fixture.remotes.applyCommand = vi.fn(async ({ command }) => ({
      commandId: command.commandId,
      status: "pending" as const,
      revision: 0,
    }));
    fixture.remotes.readCommandResult = vi.fn(async ({ commandId }) => ({
      commandId,
      status: "failed" as const,
      revision: 0,
      code: "RENDER_INTERRUPTED",
      message: "변환이 중단되어 적용하지 않았어요.",
    }));
    const controller = fixture.createController();
    await controller.pair({ code: "12345678" });
    await controller.execute({ type: "output.setGain", value: 0.5 });
    await controller.poll();
    expect(controller.getSnapshot().pendingCommand).toBeNull();
    expect(controller.getSnapshot().error).toContain("적용하지 않았어요");
    expect(controller.getSnapshot().status).toBe("connected");
  });

  test("브리지 리비전으로 편집하고 새로고침한 컨트롤러가 서버 상태를 복구한다", async () => {
    const fixture = createFixture();
    const first = fixture.createController();
    await first.pair({ code: "12345678" });
    await first.execute({ type: "output.setGain", value: 0.5 });
    expect(fixture.remotes.applyCommand).toHaveBeenCalledWith({
      token: "a".repeat(64),
      command: {
        protocolVersion: PROTOCOL_VERSION,
        projectId: initialSnapshot.projectId,
        commandId: "command-1",
        expectedRevision: 0,
        operation: { type: "output.setGain", value: 0.5 },
      },
    });
    first.dispose();
    const reloaded = fixture.createController();
    await reloaded.reconnect();
    expect(reloaded.getSnapshot().snapshot?.revision).toBe(1);
    expect(reloaded.getSnapshot().snapshot?.outputGain).toBe(0.5);
    expect(fixture.remotes.applyCommand).toHaveBeenCalledTimes(1);
  });

  test("응답 유실 후 새 명령을 실행하지 않고 같은 ID의 결과부터 조회한다", async () => {
    const fixture = createFixture();
    fixture.remotes.applyCommand = vi.fn(async () => {
      throw new TypeError("network lost");
    });
    const first = fixture.createController();
    await first.pair({ code: "12345678" });
    await first.execute({ type: "output.setGain", value: 0.5 });
    await first.execute({ type: "output.setGain", value: 0.9 });
    expect(fixture.remotes.applyCommand).toHaveBeenCalledTimes(1);
    expect(first.getSnapshot().pendingCommand?.commandId).toBe("command-1");
    fixture.setSnapshot({ ...initialSnapshot, revision: 3, outputGain: 0.7 });
    const reloaded = fixture.createController();
    await reloaded.reconnect();
    expect(fixture.remotes.readCommandResult).toHaveBeenCalledWith({
      token: "a".repeat(64),
      commandId: "command-1",
    });
    expect(reloaded.getSnapshot().pendingCommand).toBeNull();
    expect(reloaded.getSnapshot().snapshot?.revision).toBe(3);
    expect(fixture.remotes.applyCommand).toHaveBeenCalledTimes(1);
  });

  test("리비전 충돌은 서버의 최신 상태와 거절 이유를 표시한다", async () => {
    const fixture = createFixture();
    fixture.remotes.applyCommand = vi.fn(async () => {
      throw new BridgeRequestError(
        409,
        "REVISION_CONFLICT",
        "최신 상태를 확인해 주세요.",
      );
    });
    const controller = fixture.createController();
    await controller.pair({ code: "12345678" });
    fixture.setSnapshot({ ...initialSnapshot, revision: 4 });
    await controller.execute({ type: "output.setGain", value: 0.5 });
    expect(controller.getSnapshot().snapshot?.revision).toBe(4);
    expect(controller.getSnapshot().pendingCommand).toBeNull();
    expect(controller.getSnapshot().error).toContain("최신 상태");
  });

  test("복구 정보를 저장할 수 없으면 서버 편집을 실행하지 않는다", async () => {
    const fixture = createFixture();
    fixture.storage.write({ token: "a".repeat(64), pendingCommand: null });
    const controller = fixture.createController({
      ...fixture.storage,
      write: () => {
        throw new Error("quota");
      },
    });
    await controller.reconnect();
    await controller.execute({ type: "output.setGain", value: 0.5 });
    expect(fixture.remotes.applyCommand).not.toHaveBeenCalled();
    expect(controller.getSnapshot().error).toContain("보내지 않았습니다");
  });

  test("완료 후 storage 저장이 실패해도 미완료 ID를 보존하고 재연결로 조회한다", async () => {
    const fixture = createFixture();
    let writes = 0;
    const controller = fixture.createController({
      ...fixture.storage,
      write: (session) => {
        ++writes;
        if (writes === 3) throw new Error("quota after response");
        fixture.storage.write(session);
      },
    });
    await controller.pair({ code: "12345678" });
    await controller.execute({ type: "output.setGain", value: 0.5 });
    expect(controller.getSnapshot().pendingCommand?.commandId).toBe(
      "command-1",
    );
    expect(controller.getSnapshot().error).toContain("복구");
    await controller.reconnect();
    expect(controller.getSnapshot().pendingCommand).toBeNull();
    expect(fixture.remotes.applyCommand).toHaveBeenCalledTimes(1);
    expect(fixture.remotes.readCommandResult).toHaveBeenCalledTimes(1);
  });

  test("브라우저 복구 정보를 읽지 못하면 원문을 덮어쓰거나 새 연결을 승인하지 않는다", async () => {
    const fixture = createFixture();
    const write = vi.fn();
    const controller = fixture.createController({
      ...fixture.storage,
      read: () => {
        throw new Error("storage unavailable");
      },
      write,
    });
    await controller.pair({ code: "12345678" });
    await controller.execute({ type: "transport.stop" });
    expect(fixture.remotes.pair).not.toHaveBeenCalled();
    expect(fixture.remotes.applyCommand).not.toHaveBeenCalled();
    expect(write).not.toHaveBeenCalled();
    expect(controller.getSnapshot().error).toContain("복구 정보");
  });

  test("프로젝트가 바뀌면 이전 미완료 명령의 수동 재전송도 보내지 않는다", async () => {
    const fixture = createFixture();
    fixture.remotes.applyCommand = vi.fn(async () => {
      throw new TypeError("response lost");
    });
    const controller = fixture.createController();
    await controller.pair({ code: "12345678" });
    await controller.execute({ type: "output.setGain", value: 0.5 });
    const previous = fixture.storage.read().pendingCommand;
    fixture.setSnapshot({
      ...initialSnapshot,
      projectId: "bridge-" + "b".repeat(32),
    });
    await controller.retryPending();
    expect(fixture.remotes.applyCommand).toHaveBeenCalledTimes(1);
    expect(fixture.storage.read().pendingCommand).toEqual(previous);
    expect(controller.getSnapshot().error).toContain("다른 프로젝트");
  });

  test("브리지 저장 실패 상태에서는 추가 편집을 만들지 않는다", async () => {
    const fixture = createFixture();
    fixture.setSnapshot({ ...initialSnapshot, recoveryRequired: true });
    const controller = fixture.createController();
    await controller.pair({ code: "12345678" });
    await controller.execute({ type: "output.setGain", value: 0.5 });
    expect(fixture.remotes.applyCommand).not.toHaveBeenCalled();
    expect(controller.getSnapshot().error).toContain("복구");
  });

  test("읽기 전용에서도 명시적인 프로젝트 v2 열기만 복구 경로로 허용한다", async () => {
    const fixture = createFixture();
    fixture.setSnapshot({ ...initialSnapshot, recoveryRequired: true });
    const controller = fixture.createController();
    await controller.pair({ code: "12345678" });
    await controller.execute({ type: "project.exportDocument" });
    expect(fixture.remotes.applyCommand).not.toHaveBeenCalled();
    await controller.execute({ type: "project.importDocument" });
    expect(fixture.remotes.applyCommand).toHaveBeenCalledOnce();
  });

  test("세션 만료와 버전 불일치를 편집 가능한 연결로 표시하지 않는다", async () => {
    const fixture = createFixture();
    const controller = fixture.createController();
    await controller.pair({ code: "12345678" });
    fixture.remotes.readSnapshot = vi.fn(async () => {
      throw new BridgeRequestError(
        401,
        "SESSION_EXPIRED",
        "다시 승인해 주세요.",
      );
    });
    await controller.poll();
    expect(controller.getSnapshot().status).toBe("reauthorize");
    fixture.remotes.checkVersion = vi.fn(async () => {
      throw new BridgeRequestError(409, "VERSION_MISMATCH", "버전이 다릅니다.");
    });
    await controller.reconnect();
    await controller.execute({ type: "transport.stop" });
    expect(fixture.remotes.applyCommand).not.toHaveBeenCalled();
    expect(controller.getSnapshot().error).toContain("버전");
  });

  test.each(["success", "failure"])(
    "늦은 폴링 %s는 편집 후 최신 상태를 덮어쓰지 않는다",
    async (outcome) => {
      const fixture = createFixture();
      const controller = fixture.createController();
      await controller.pair({ code: "12345678" });
      let resolveLate!: (snapshot: BridgeSnapshot) => void;
      let rejectLate!: (reason: Error) => void;
      vi.mocked(fixture.remotes.readSnapshot).mockImplementationOnce(
        () =>
          new Promise((resolve, reject) => {
            resolveLate = resolve;
            rejectLate = reject;
          }),
      );
      const polling = controller.poll();
      await controller.execute({ type: "output.setGain", value: 0.5 });
      if (outcome === "success") resolveLate(initialSnapshot);
      else rejectLate(new TypeError("old request failed"));
      await polling;
      expect(controller.getSnapshot().snapshot?.revision).toBe(1);
      expect(controller.getSnapshot().snapshot?.outputGain).toBe(0.5);
      expect(controller.getSnapshot().status).toBe("connected");
    },
  );

  test("완료 기록이 없는 명령은 같은 ID로만 재전송한다", async () => {
    const fixture = createFixture();
    const first = fixture.createController();
    await first.pair({ code: "12345678" });
    fixture.remotes.applyCommand = vi.fn(async () => {
      throw new TypeError("lost");
    });
    await first.execute({ type: "output.setGain", value: 0.5 });
    fixture.remotes.readCommandResult = vi.fn(async () => {
      throw new BridgeRequestError(404, "COMMAND_UNKNOWN", "기록 없음");
    });
    await first.reconnect();
    expect(first.getSnapshot().pendingCommand?.commandId).toBe("command-1");
    fixture.remotes.applyCommand = vi.fn(async ({ command }) => ({
      commandId: command.commandId,
      status: "applied" as const,
      revision: 1,
    }));
    await first.retryPending();
    expect(fixture.remotes.applyCommand).toHaveBeenCalledWith(
      expect.objectContaining({
        command: expect.objectContaining({ commandId: "command-1" }),
      }),
    );
    expect(first.getSnapshot().pendingCommand).toBeNull();
  });

  test("파일은 브리지에 보관한 뒤 일반 명령 ID로 한 번만 프로젝트에 적용한다", async () => {
    const fixture = createFixture();
    const assetId = "a".repeat(64);
    const upload = vi.fn(
      async ({ onProgress }: { onProgress: (value: number) => void }) => {
        onProgress(100);
        return { assetId, name: "sample.wav", byteLength: 100 };
      },
    );
    const controller = createBridgeController({
      remotes: fixture.remotes,
      sessionStorage: fixture.storage,
      createCommandId: () => "import-command",
      sampleUploader: { upload },
    });
    const file = new File(["wave"], "sample.wav");
    await controller.pair({ code: "12345678" });
    await controller.uploadSample(file);
    expect(upload).toHaveBeenCalledWith(
      expect.objectContaining({ token: "a".repeat(64), file }),
    );
    expect(fixture.remotes.applyCommand).toHaveBeenCalledWith(
      expect.objectContaining({
        command: {
          protocolVersion: PROTOCOL_VERSION,
          projectId: initialSnapshot.projectId,
          commandId: "import-command",
          expectedRevision: 0,
          operation: { type: "sample.useAsset", assetId },
        },
      }),
    );
    expect(controller.getSnapshot().pendingCommand).toBeNull();
    expect(controller.getSnapshot().uploadProgress).toBeNull();
  });

  test("파일 전송 거절은 프로젝트 명령을 만들지 않고 이유를 표시한다", async () => {
    const fixture = createFixture();
    const controller = createBridgeController({
      remotes: fixture.remotes,
      sessionStorage: fixture.storage,
      sampleUploader: {
        upload: async () => {
          throw new BridgeRequestError(
            422,
            "ASSET_INVALID",
            "파일 체크섬이 일치하지 않습니다.",
          );
        },
      },
    });
    await controller.pair({ code: "12345678" });
    await controller.uploadSample(new File(["wave"], "sample.wav"));
    expect(fixture.remotes.applyCommand).not.toHaveBeenCalled();
    expect(controller.getSnapshot().pendingCommand).toBeNull();
    expect(controller.getSnapshot().status).toBe("connected");
    expect(controller.getSnapshot().error).toContain("체크섬");
  });

  test("파일 업로드 중 프로젝트가 바뀌면 현재 프로젝트에 자동으로 적용하지 않는다", async () => {
    const fixture = createFixture();
    const controller = createBridgeController({
      remotes: fixture.remotes,
      sessionStorage: fixture.storage,
      sampleUploader: {
        upload: async () => {
          fixture.setSnapshot({
            ...initialSnapshot,
            projectId: "bridge-" + "b".repeat(32),
          });
          return {
            assetId: "a".repeat(64),
            name: "sample.wav",
            byteLength: 100,
          };
        },
      },
    });
    await controller.pair({ code: "12345678" });
    await controller.uploadSample(new File(["wave"], "sample.wav"));
    expect(fixture.remotes.applyCommand).not.toHaveBeenCalled();
    expect(controller.getSnapshot().error).toContain("프로젝트가 바뀌어");
  });
});

test("AI 계획은 요청 ID와 원래 기준 리비전을 한 개 명령으로 보존한다", async () => {
  const fixture = createFixture();
  fixture.storage.write({ token: "a".repeat(64), pendingCommand: null });
  fixture.setSnapshot({ ...initialSnapshot, revision: 9 });
  const controller = fixture.createController();
  await controller.reconnect();
  await controller.execute({
    type: "project.applyAiPlan",
    plan: {
      format: "ayotbi.ai-plan",
      schemaVersion: 1,
      requestId: "original-request",
      projectId: initialSnapshot.projectId,
      expectedRevision: 5,
      operations: [
        { type: "output.setGain", value: 0.4 },
        {
          type: "mixer.setTrack",
          trackIndex: 1,
          gain: 0.5,
          pan: 0,
          muted: false,
          solo: false,
        },
      ],
    },
  });
  expect(fixture.remotes.applyCommand).toHaveBeenCalledTimes(1);
  expect(fixture.remotes.applyCommand).toHaveBeenCalledWith(
    expect.objectContaining({
      command: expect.objectContaining({
        commandId: "ai-original-request",
        expectedRevision: 5,
        operation: expect.objectContaining({ type: "project.applyAiPlan" }),
      }),
    }),
  );
  controller.dispose();
});

describe("편집과 독립적인 안전 정지", () => {
  function deferred<T>() {
    let resolve!: (value: T) => void;
    let reject!: (error: Error) => void;
    const promise = new Promise<T>((success, failure) => {
      resolve = success;
      reject = failure;
    });
    return { promise, resolve, reject };
  }

  test.each(["stop-first", "edit-first"])(
    "동시 편집의 원문과 busy 상태를 보존한다: %s",
    async (order) => {
      const fixture = createFixture();
      fixture.setSnapshot({ ...initialSnapshot, playing: true });
      const editor =
        deferred<Awaited<ReturnType<BridgeRemotes["applyCommand"]>>>();
      const stopped =
        deferred<Awaited<ReturnType<BridgeRemotes["applyCommand"]>>>();
      fixture.remotes.applyCommand = vi.fn(({ command }) =>
        command.operation.type === "transport.stop"
          ? stopped.promise
          : editor.promise,
      );
      const controller = fixture.createController();
      await controller.pair({ code: "12345678" });
      const edit = controller.execute({ type: "output.setGain", value: 0.6 });
      const original = fixture.storage.read();
      const stop = controller.stopPlayback();
      await controller.stopPlayback(); // 연속 클릭은 정지 요청을 중복 생성하지 않는다.
      expect(fixture.remotes.applyCommand).toHaveBeenCalledTimes(2);
      expect(fixture.remotes.applyCommand).toHaveBeenLastCalledWith({
        token: "a".repeat(64),
        command: {
          protocolVersion: PROTOCOL_VERSION,
          projectId: initialSnapshot.projectId,
          commandId: "stop-command-1",
          expectedRevision: 0,
          operation: { type: "transport.stop" },
        },
      });
      expect(fixture.storage.read()).toEqual(original);
      expect(controller.getSnapshot().isBusy).toBe(true);
      expect(controller.getSnapshot().isStopping).toBe(true);
      fixture.setSnapshot({
        ...initialSnapshot,
        playing: false,
        revision: 1,
        outputGain: 0.6,
      });
      if (order === "stop-first") {
        stopped.resolve({
          commandId: "stop-command-1",
          status: "applied" as const,
          revision: 0,
        });
        await stop;
        expect(controller.getSnapshot().isBusy).toBe(true);
        expect(fixture.storage.read()).toEqual(original);
        editor.resolve({
          commandId: "command-1",
          status: "applied" as const,
          revision: 1,
        });
        await edit;
      } else {
        editor.resolve({
          commandId: "command-1",
          status: "applied" as const,
          revision: 1,
        });
        await edit;
        expect(controller.getSnapshot().isBusy).toBe(false);
        stopped.resolve({
          commandId: "stop-command-1",
          status: "applied" as const,
          revision: 0,
        });
        await stop;
      }
      expect(controller.getSnapshot().snapshot?.revision).toBe(1);
      expect(controller.getSnapshot().snapshot?.playing).toBe(false);
      expect(controller.getSnapshot().isStopping).toBe(false);
      expect(fixture.storage.read().pendingCommand).toBeNull();
    },
  );

  test("서버 준비 중 보류 편집을 보존하고 execute 정지도 별도로 보낸다", async () => {
    const fixture = createFixture();
    fixture.setSnapshot({
      ...initialSnapshot,
      playing: true,
      preparingSample: true,
    });
    fixture.remotes.applyCommand = vi.fn(async ({ command }) => ({
      commandId: command.commandId,
      status:
        command.operation.type === "transport.stop"
          ? ("applied" as const)
          : ("pending" as const),
      revision: 0,
    }));
    const controller = fixture.createController();
    await controller.pair({ code: "12345678" });
    await controller.execute({ type: "output.setGain", value: 0.5 });
    const original = fixture.storage.read();
    fixture.setSnapshot({
      ...initialSnapshot,
      playing: false,
      preparingSample: true,
    });
    await controller.execute({ type: "transport.stop" });
    expect(fixture.storage.read()).toEqual(original);
    expect(controller.getSnapshot().pendingCommand).toEqual(
      original.pendingCommand,
    );
    expect(controller.getSnapshot().snapshot?.playing).toBe(false);
    expect(fixture.remotes.applyCommand).toHaveBeenCalledTimes(2);
  });

  test("편집 응답 유실·읽기 전용·storage 실패 중에도 정지는 세션에 쓰지 않는다", async () => {
    const fixture = createFixture();
    fixture.setSnapshot({
      ...initialSnapshot,
      playing: true,
      recoveryRequired: true,
      lastError: "worker failure",
    });
    fixture.storage.write({
      token: "a".repeat(64),
      pendingCommand: {
        protocolVersion: 2,
        commandId: "original-edit",
        expectedRevision: 0,
        operation: { type: "sample.setEdits", untouched: [1, 2] },
      },
    });
    const write = vi.fn(() => {
      throw new Error("quota");
    });
    fixture.remotes.readCommandResult = vi.fn(async () => {
      throw new TypeError("worker failed");
    });
    fixture.remotes.applyCommand = vi.fn(async ({ command }) => {
      fixture.setSnapshot({
        ...initialSnapshot,
        playing: false,
        recoveryRequired: true,
        lastError: "worker failure",
      });
      return {
        commandId: command.commandId,
        status: "applied" as const,
        revision: 0,
      };
    });
    const controller = fixture.createController({ ...fixture.storage, write });
    await controller.reconnect();
    expect(controller.getSnapshot().status).toBe("unavailable");
    const original = fixture.storage.read();
    await controller.stopPlayback();
    expect(fixture.storage.read()).toEqual(original);
    expect(write).not.toHaveBeenCalled();
    expect(fixture.remotes.applyCommand).toHaveBeenCalledTimes(1);
    expect(controller.getSnapshot().snapshot?.lastError).toBe("worker failure");
    expect(controller.getSnapshot().error).toContain("브리지 연결");
  });

  test("정지 응답이 유실되면 정지 ID만 조회하고 편집 ID는 재전송하지 않는다", async () => {
    const fixture = createFixture();
    fixture.setSnapshot({ ...initialSnapshot, playing: true });
    const controller = fixture.createController();
    await controller.pair({ code: "12345678" });
    fixture.remotes.applyCommand = vi.fn(async ({ command }) => {
      if (command.operation.type !== "transport.stop")
        return {
          commandId: command.commandId,
          status: "pending" as const,
          revision: 0,
        };
      throw new TypeError("lost stop response");
    });
    await controller.execute({ type: "output.setGain", value: 0.5 });
    const original = fixture.storage.read();
    fixture.remotes.readCommandResult = vi.fn(async ({ commandId }) => ({
      commandId,
      status: "pending" as const,
      revision: 0,
    }));
    await controller.stopPlayback();
    expect(controller.getSnapshot().stopMessage).toContain("같은 정지 ID");
    expect(fixture.storage.read()).toEqual(original);
    expect(fixture.remotes.readCommandResult).toHaveBeenCalledWith({
      token: "a".repeat(64),
      commandId: "stop-command-1",
    });
    fixture.setSnapshot({ ...initialSnapshot, playing: false });
    await controller.stopPlayback();
    expect(fixture.remotes.applyCommand).toHaveBeenCalledTimes(2);
    expect(fixture.storage.read()).toEqual(original);
    expect(controller.getSnapshot().stopMessage).toBe("");
  });

  test("읽기 전용 정지의 완료 기록이 없어도 snapshot으로 정지를 확인한다", async () => {
    const fixture = createFixture();
    fixture.setSnapshot({
      ...initialSnapshot,
      playing: true,
      recoveryRequired: true,
    });
    const controller = fixture.createController();
    await controller.pair({ code: "12345678" });
    fixture.remotes.applyCommand = vi.fn(async () => {
      fixture.setSnapshot({ ...initialSnapshot, recoveryRequired: true });
      throw new TypeError("lost");
    });
    fixture.remotes.readCommandResult = vi.fn(async () => {
      throw new BridgeRequestError(404, "COMMAND_UNKNOWN", "기록 없음");
    });
    await controller.stopPlayback();
    expect(controller.getSnapshot().snapshot?.playing).toBe(false);
    expect(controller.getSnapshot().stopMessage).toBe("");
    expect(fixture.storage.read().pendingCommand).toBeNull();
  });

  test("프로젝트 전환 충돌은 현재 상태만 갱신하며 새 프로젝트 정지를 만들지 않는다", async () => {
    const fixture = createFixture();
    fixture.setSnapshot({ ...initialSnapshot, playing: true });
    const controller = fixture.createController();
    await controller.pair({ code: "12345678" });
    const original = fixture.storage.read();
    fixture.remotes.applyCommand = vi.fn(async () => {
      fixture.setSnapshot({
        ...initialSnapshot,
        projectId: "bridge-" + "b".repeat(32),
        playing: true,
      });
      throw new BridgeRequestError(409, "PROJECT_CONFLICT", "프로젝트가 바뀜");
    });
    await controller.stopPlayback();
    await controller.poll();
    expect(controller.getSnapshot().snapshot?.projectId).toBe(
      "bridge-" + "b".repeat(32),
    );
    expect(controller.getSnapshot().stopMessage).toContain("프로젝트가 바뀌어");
    expect(fixture.remotes.applyCommand).toHaveBeenCalledTimes(1);
    expect(fixture.storage.read()).toEqual(original);
  });

  test("정지 응답 후 늦은 과거 snapshot은 현재 상태를 덮어쓰지 않는다", async () => {
    const fixture = createFixture();
    fixture.setSnapshot({ ...initialSnapshot, playing: true });
    const controller = fixture.createController();
    await controller.pair({ code: "12345678" });
    const late = deferred<BridgeSnapshot>();
    vi.mocked(fixture.remotes.readSnapshot).mockImplementationOnce(
      () => late.promise,
    );
    const polling = controller.poll();
    fixture.remotes.applyCommand = vi.fn(async ({ command }) => {
      fixture.setSnapshot({ ...initialSnapshot, playing: false, revision: 4 });
      return {
        commandId: command.commandId,
        status: "applied" as const,
        revision: 1,
      };
    });
    await controller.stopPlayback();
    late.resolve({ ...initialSnapshot, playing: true });
    await polling;
    expect(controller.getSnapshot().snapshot?.playing).toBe(false);
    expect(controller.getSnapshot().snapshot?.revision).toBe(4);
  });
});

test("정지 확인 폴링은 계속 실행 중인 편집의 ID를 재전송하거나 완료 처리하지 않는다", async () => {
  const fixture = createFixture();
  fixture.setSnapshot({ ...initialSnapshot, playing: true });
  let finishEdit!: (
    value: Awaited<ReturnType<BridgeRemotes["applyCommand"]>>,
  ) => void;
  fixture.remotes.applyCommand = vi.fn(async ({ command }) => {
    if (command.operation.type === "transport.stop")
      throw new TypeError("stop response lost");
    return new Promise<Awaited<ReturnType<BridgeRemotes["applyCommand"]>>>(
      (resolve) => {
        finishEdit = resolve;
      },
    );
  });
  fixture.remotes.readCommandResult = vi.fn(async ({ commandId }) => ({
    commandId,
    status: "pending" as const,
    revision: 0,
  }));
  const controller = fixture.createController();
  await controller.pair({ code: "12345678" });
  const edit = controller.execute({ type: "output.setGain", value: 0.6 });
  const original = fixture.storage.read();
  await controller.stopPlayback();
  fixture.setSnapshot({ ...initialSnapshot, playing: false });
  fixture.remotes.readCommandResult = vi.fn(async ({ commandId }) => ({
    commandId,
    status: "applied" as const,
    revision: 0,
  }));
  await controller.poll();
  expect(fixture.remotes.readCommandResult).toHaveBeenCalledTimes(1);
  expect(fixture.remotes.readCommandResult).toHaveBeenCalledWith({
    token: "a".repeat(64),
    commandId: "stop-command-1",
  });
  expect(fixture.remotes.applyCommand).toHaveBeenCalledTimes(2);
  expect(fixture.storage.read()).toEqual(original);
  expect(controller.getSnapshot().isBusy).toBe(true);
  expect(controller.getSnapshot().stopMessage).toBe("");
  finishEdit({ commandId: "command-1", status: "pending", revision: 0 });
  await edit;
  expect(fixture.storage.read()).toEqual(original);
});

test("정지 POST가 거절되거나 기록이 없으면 자동 재전송 없이 새 사용자 클릭을 기다린다", async () => {
  const fixture = createFixture();
  fixture.setSnapshot({ ...initialSnapshot, playing: true });
  const controller = fixture.createController();
  await controller.pair({ code: "12345678" });
  fixture.remotes.applyCommand = vi.fn(async () => {
    throw new TypeError("not delivered");
  });
  fixture.remotes.readCommandResult = vi.fn(async () => {
    throw new BridgeRequestError(404, "COMMAND_UNKNOWN", "기록 없음");
  });
  await controller.stopPlayback();
  await controller.poll();
  expect(fixture.remotes.applyCommand).toHaveBeenCalledTimes(1);
  expect(controller.getSnapshot().stopMessage).toContain("다시 정지");
  expect(controller.getSnapshot().pendingCommand).toBeNull();
});
