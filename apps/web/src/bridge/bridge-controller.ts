import {
  PROTOCOL_VERSION,
  bridgeCommandSchema,
  type BridgeCommand,
  type BridgeSnapshot,
  type CommandOperation,
} from "@ayotbi/protocol";
import {
  BridgeRequestError,
  type BridgeRemotes,
} from "./remotes/bridge-remotes";
import type {
  BridgeSessionStorage,
  StoredBridgeCommand,
} from "./bridge-session-storage";
import { BridgeStorageError } from "./bridge-session-storage";
import {
  createSampleUploader,
  type SampleUploader,
} from "./remotes/sample-upload";

export type BridgeConnectionState = {
  status:
    "disconnected" | "connecting" | "connected" | "unavailable" | "reauthorize";
  snapshot: BridgeSnapshot | null;
  pendingCommand: StoredBridgeCommand | null;
  isBusy: boolean;
  isStopping: boolean;
  canStopPlayback: boolean;
  stopMessage: string;
  uploadProgress: number | null;
  error: string;
};

export function createBridgeController({
  remotes,
  sessionStorage,
  createCommandId = () => crypto.randomUUID(),
  sampleUploader = createSampleUploader(),
}: {
  remotes: BridgeRemotes;
  sessionStorage: BridgeSessionStorage;
  createCommandId?: () => string;
  sampleUploader?: SampleUploader;
}) {
  let session: ReturnType<BridgeSessionStorage["read"]> = {
    token: null,
    pendingCommand: null,
  };
  let storageReadFailed = false;
  try {
    session = sessionStorage.read();
  } catch {
    storageReadFailed = true;
  }
  let state: BridgeConnectionState = {
    status: storageReadFailed ? "unavailable" : "disconnected",
    snapshot: null,
    pendingCommand: session.pendingCommand,
    isBusy: false,
    isStopping: false,
    canStopPlayback: false,
    stopMessage: "",
    uploadProgress: null,
    error: storageReadFailed ? new BridgeStorageError().message : "",
  };
  const listeners = new Set<() => void>();
  let disposed = false;
  let snapshotRequestVersion = 0;
  let protocolConfirmed = false;
  let pendingStop: { command: BridgeCommand; token: string } | null = null;

  function update(changes: Partial<BridgeConnectionState>) {
    if (disposed) return;
    const next = { ...state, ...changes };
    next.canStopPlayback = !!(
      session.token &&
      next.snapshot &&
      protocolConfirmed &&
      next.status !== "reauthorize"
    );
    if (JSON.stringify(state) === JSON.stringify(next)) return;
    state = next;
    for (const listener of listeners) listener();
  }

  function saveSession(changes: Partial<typeof session>) {
    const next = { ...session, ...changes };
    // 요청 전에 복구할 ID를 저장할 수 없으면 명령을 보내지 않는다.
    try {
      sessionStorage.write(next);
    } catch {
      throw new BridgeStorageError();
    }
    session = next;
    update({ pendingCommand: session.pendingCommand });
  }

  function reportFailure(error: unknown) {
    if (
      error instanceof BridgeRequestError &&
      error.code === "VERSION_MISMATCH"
    )
      protocolConfirmed = false;
    const requiresPairing =
      error instanceof BridgeRequestError && error.status === 401;
    update({
      status: requiresPairing ? "reauthorize" : "unavailable",
      error:
        error instanceof BridgeRequestError ||
        error instanceof BridgeStorageError
          ? error.message
          : "브리지 연결을 확인해 주세요. Chrome의 로컬 접근 권한·브리지 실행·허용 사이트를 확인한 뒤 다시 연결할 수 있습니다.",
    });
  }

  function recoverSessionRead() {
    if (!storageReadFailed) return true;
    try {
      session = sessionStorage.read();
      storageReadFailed = false;
      update({ pendingCommand: session.pendingCommand });
      return true;
    } catch {
      reportFailure(new BridgeStorageError());
      return false;
    }
  }

  async function refresh() {
    if (!session.token) return;
    const token = session.token;
    const requestVersion = ++snapshotRequestVersion;
    let snapshot: BridgeSnapshot;
    try {
      snapshot = await remotes.readSnapshot({ token });
    } catch (error) {
      if (
        requestVersion !== snapshotRequestVersion ||
        session.token !== token ||
        disposed
      )
        return;
      throw error;
    }
    if (
      requestVersion !== snapshotRequestVersion ||
      session.token !== token ||
      disposed
    )
      return;
    update({ snapshot, status: "connected" });
  }

  async function resolvePending() {
    if (!session.token || !session.pendingCommand) return;
    const result = await remotes.readCommandResult({
      token: session.token,
      commandId: session.pendingCommand.commandId,
    });
    if (result.commandId !== session.pendingCommand.commandId)
      throw new Error("명령 결과 식별자 불일치");
    // 준비 중에는 같은 명령을 다시 보내지 않고 완료 기록을 기다린다.
    if (result.status === "pending") {
      update({
        error: "편집을 준비하고 있어요. 정지는 계속 사용할 수 있어요.",
      });
      return;
    }
    // 완료 응답에 담긴 과거 리비전으로 현재 화면을 덮어쓰지 않는다.
    await refresh();
    saveSession({ pendingCommand: null });
    update({ error: result.status === "failed" ? result.message : "" });
  }

  async function reconnect() {
    if (state.isBusy || disposed) return;
    if (!recoverSessionRead()) return;
    update({ status: "connecting", isBusy: true, error: "" });
    try {
      await remotes.checkVersion();
      protocolConfirmed = true;
      if (!session.token) {
        update({ status: "reauthorize" });
        return;
      }
      await refresh();
      if (session.pendingCommand) await resolvePending();
    } catch (error) {
      reportFailure(error);
    } finally {
      update({ isBusy: false });
    }
  }

  async function pair({ code }: { code: string }) {
    if (state.isBusy || disposed) return;
    if (!recoverSessionRead()) return;
    update({ status: "connecting", isBusy: true, error: "" });
    try {
      await remotes.checkVersion();
      protocolConfirmed = true;
      const result = await remotes.pair({ code });
      saveSession({ token: result.token });
      await refresh();
      if (session.pendingCommand) await resolvePending();
    } catch (error) {
      reportFailure(error);
    } finally {
      update({ isBusy: false });
    }
  }

  async function sendCommand(command: BridgeCommand) {
    if (!session.token) return;
    update({ isBusy: true, error: "" });
    try {
      const result = await remotes.applyCommand({
        token: session.token,
        command,
      });
      if (result.commandId !== command.commandId)
        throw new Error("명령 결과 식별자 불일치");
      if (result.status !== "pending") saveSession({ pendingCommand: null });
      await refresh();
      update({
        error:
          result.status === "failed"
            ? result.message
            : result.status === "pending"
              ? "편집을 준비하고 있어요. 완료되면 편집을 이어갈 수 있어요."
              : "",
      });
    } catch (error) {
      if (
        error instanceof BridgeRequestError &&
        [400, 409, 422].includes(error.status)
      ) {
        try {
          saveSession({ pendingCommand: null });
        } catch (storageError) {
          reportFailure(storageError);
          return;
        }
        try {
          await refresh();
        } catch {
          /* 원래 명령의 거절 사유를 보존한다. */
        }
        update({ error: error.message });
      } else reportFailure(error);
    } finally {
      update({ isBusy: false });
    }
  }

  async function stopPlayback() {
    if (
      disposed ||
      state.isStopping ||
      !state.canStopPlayback ||
      !session.token ||
      !state.snapshot
    )
      return;
    const existing = pendingStop;
    const stop = existing ?? {
      token: session.token,
      command: bridgeCommandSchema.parse({
        protocolVersion: PROTOCOL_VERSION,
        projectId: state.snapshot.projectId,
        commandId: `stop-${createCommandId()}`,
        expectedRevision: state.snapshot.revision,
        operation: { type: "transport.stop" },
      }),
    };
    pendingStop = stop;
    update({ isStopping: true, stopMessage: "정지 상태를 확인하고 있어요." });
    const isCurrent = () => !disposed && session.token === stop.token;
    try {
      let result: Awaited<ReturnType<BridgeRemotes["applyCommand"]>> | null =
        null;
      let rejection = "";
      let resultMissing = false;
      try {
        result = existing
          ? await remotes.readCommandResult({
              token: stop.token,
              commandId: stop.command.commandId,
            })
          : await remotes.applyCommand({
              token: stop.token,
              command: stop.command,
            });
        if (result.commandId !== stop.command.commandId)
          throw new Error("정지 결과 식별자 불일치");
      } catch (error) {
        result = null;
        if (!isCurrent()) return;
        if (error instanceof BridgeRequestError && error.status === 401) {
          update({
            status: "reauthorize",
            stopMessage: "정지하려면 브리지 연결을 다시 승인해 주세요.",
          });
          return;
        }
        if (
          error instanceof BridgeRequestError &&
          [400, 409, 422].includes(error.status)
        ) {
          rejection = error.message;
          pendingStop = null;
          if (error.code === "VERSION_MISMATCH") protocolConfirmed = false;
        } else if (
          existing &&
          error instanceof BridgeRequestError &&
          error.status === 404
        ) {
          resultMissing = true;
        } else if (!existing) {
          // 응답 유실은 이 정지 ID만 조회한다. 편집의 보류 ID/본문은 건드리지 않는다.
          try {
            const queried = await remotes.readCommandResult({
              token: stop.token,
              commandId: stop.command.commandId,
            });
            if (queried.commandId === stop.command.commandId) result = queried;
          } catch (lookupError) {
            resultMissing =
              lookupError instanceof BridgeRequestError &&
              lookupError.status === 404;
            // 읽기 전용 정지는 ledger가 없을 수 있어 현재 재생 상태도 확인한다.
          }
        }
      }
      if (!isCurrent()) return;
      await refresh();
      if (!isCurrent()) return;
      if (state.snapshot?.projectId !== stop.command.projectId) {
        pendingStop = null;
        update({
          stopMessage: "프로젝트가 바뀌어 현재 재생 상태를 다시 확인했어요.",
        });
      } else if (state.snapshot?.playing === false) {
        pendingStop = null;
        update({ stopMessage: "" });
      } else if (resultMissing) {
        pendingStop = null;
        update({
          stopMessage:
            "정지 기록을 찾지 못했어요. 현재 재생 중이면 다시 정지를 눌러 주세요.",
        });
      } else if (rejection || result?.status === "failed") {
        pendingStop = null;
        update({
          stopMessage:
            rejection || (result?.status === "failed" ? result.message : ""),
        });
      } else if (result?.status === "applied") {
        pendingStop = null;
        update({
          stopMessage: "현재 다시 재생 중이에요. 필요하면 정지를 눌러 주세요.",
        });
      } else {
        update({
          stopMessage:
            "정지 결과를 아직 확인하지 못했어요. 같은 정지 ID로 상태만 다시 확인해요.",
        });
      }
    } catch (error) {
      if (isCurrent())
        update({
          ...(error instanceof BridgeRequestError && error.status === 401
            ? { status: "reauthorize" as const }
            : {}),
          stopMessage:
            "정지 상태를 확인하지 못했어요. 브리지 앱의 정지도 사용할 수 있어요.",
        });
    } finally {
      if (session.token !== stop.token) pendingStop = null;
      update({ isStopping: false });
    }
  }

  return {
    getSnapshot: () => state,
    subscribe(listener: () => void) {
      listeners.add(listener);
      return () => {
        listeners.delete(listener);
      };
    },
    reconnect,
    pair,
    stopPlayback,
    async poll() {
      if (disposed || state.isStopping) return;
      if (pendingStop) await stopPlayback();
      if (disposed || state.isBusy || state.status !== "connected") return;
      try {
        if (session.pendingCommand) await resolvePending();
        else await refresh();
      } catch (error) {
        reportFailure(error);
      }
    },
    async execute(operation: CommandOperation) {
      if (operation.type === "transport.stop") {
        await stopPlayback();
        return;
      }
      if (
        disposed ||
        state.isBusy ||
        state.pendingCommand ||
        state.status !== "connected" ||
        !state.snapshot
      )
        return;
      if (
        state.snapshot.recoveryRequired &&
        operation.type !== "project.openPackage" &&
        operation.type !== "project.importDocument"
      ) {
        update({
          error:
            "브리지 저장을 확인하지 못해 편집을 중단했습니다. 백업을 열어 복구해 주세요.",
        });
        return;
      }
      const command = bridgeCommandSchema.parse({
        protocolVersion: PROTOCOL_VERSION,
        projectId: state.snapshot.projectId,
        commandId:
          operation.type === "project.applyAiPlan"
            ? `ai-${operation.plan.requestId}`
            : createCommandId(),
        expectedRevision:
          operation.type === "project.applyAiPlan"
            ? operation.plan.expectedRevision
            : state.snapshot.revision,
        operation,
      });
      try {
        saveSession({ pendingCommand: command });
      } catch {
        update({
          error: "이 탭에 복구 정보를 저장할 수 없어 편집을 보내지 않았습니다.",
        });
        return;
      }
      await sendCommand(command);
    },
    async uploadSample(file: File) {
      if (
        disposed ||
        state.isBusy ||
        state.pendingCommand ||
        state.status !== "connected" ||
        !state.snapshot ||
        !session.token
      )
        return;
      if (state.snapshot.recoveryRequired) {
        update({ error: "브리지 프로젝트를 복구한 뒤 파일을 가져와 주세요." });
        return;
      }
      const sourceProjectId = state.snapshot.projectId;
      update({ isBusy: true, uploadProgress: 0, error: "" });
      try {
        const asset = await sampleUploader.upload({
          token: session.token,
          file,
          onProgress: (uploadProgress) => update({ uploadProgress }),
        });
        // 파일 보관과 프로젝트 적용을 분리해 응답이 유실돼도 같은 명령 ID로 복구한다.
        await refresh();
        if (disposed || !state.snapshot) return;
        if (state.snapshot.projectId !== sourceProjectId) {
          update({
            error:
              "파일을 가져오는 동안 프로젝트가 바뀌어 적용하지 않았습니다. 현재 프로젝트를 확인해 주세요.",
          });
          return;
        }
        const command = bridgeCommandSchema.parse({
          protocolVersion: PROTOCOL_VERSION,
          projectId: state.snapshot.projectId,
          commandId: createCommandId(),
          expectedRevision: state.snapshot.revision,
          operation: { type: "sample.useAsset", assetId: asset.assetId },
        });
        try {
          saveSession({ pendingCommand: command });
        } catch {
          update({
            error:
              "이 탭에 복구 정보를 저장할 수 없어 가져온 파일을 적용하지 않았습니다.",
          });
          return;
        }
        await sendCommand(command);
      } catch (error) {
        if (error instanceof BridgeRequestError && error.status !== 401)
          update({ error: error.message });
        else reportFailure(error);
      } finally {
        update({ isBusy: false, uploadProgress: null });
      }
    },
    async retryPending() {
      if (disposed || state.isBusy || !session.pendingCommand || !session.token)
        return;
      const current = bridgeCommandSchema.safeParse(session.pendingCommand);
      if (!current.success) {
        update({
          error:
            "이전 버전의 미완료 명령을 보존했습니다. 결과 조회를 먼저 완료해 주세요. 이전 명령을 이 버전으로 다시 보내지 않습니다.",
        });
        return;
      }
      try {
        await refresh();
      } catch (error) {
        reportFailure(error);
        return;
      }
      if (state.snapshot?.projectId !== current.data.projectId) {
        update({
          error:
            "다른 프로젝트의 미완료 명령을 보존했습니다. 원래 프로젝트의 결과를 먼저 확인해 주세요.",
        });
        return;
      }
      await sendCommand(current.data);
    },
    dispose() {
      disposed = true;
      listeners.clear();
    },
  };
}

export type BridgeController = ReturnType<typeof createBridgeController>;
