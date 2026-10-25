import { createElement } from "react";
import { renderToStaticMarkup } from "react-dom/server";
import { expect, test, vi } from "vitest";
import { PROTOCOL_VERSION, type BridgeSnapshot } from "@ayotbi/protocol";
import { App } from "./app";
import { createBridgeController } from "./bridge/bridge-controller";
import { createBridgeRemotes } from "./bridge/remotes/bridge-remotes";

vi.mock("react", async (importOriginal) => {
  const react = await importOriginal<typeof import("react")>();
  return {
    ...react,
    useSyncExternalStore: <T>(_subscribe: unknown, read: () => T) => read(),
  };
});
vi.mock("./bridge/hooks/use-editor-lease", () => ({
  useEditorLease: () => true,
}));

const snapshot: BridgeSnapshot = {
  protocolVersion: PROTOCOL_VERSION,
  projectId: "bridge-" + "a".repeat(32),
  revision: 0,
  playing: true,
  outputGain: 0.5,
  sample: null,
  plugin: null,
  canUndo: false,
  canRedo: false,
  audioDevice: "device",
  lastError: "",
};

test.each([
  "pending",
  "preparing",
  "opening",
  "exporting",
  "readonly",
  "worker-failure",
] as const)("%s 중에도 웹 정지 버튼을 사용할 수 있다", (mode) => {
  const controller = createBridgeController({
    remotes: createBridgeRemotes(),
    sessionStorage: {
      read: () => ({ token: null, pendingCommand: null }),
      write: () => {},
      clear: () => {},
    },
  });
  const current: ReturnType<typeof controller.getSnapshot> = {
    ...controller.getSnapshot(),
    status:
      mode === "worker-failure"
        ? ("unavailable" as const)
        : ("connected" as const),
    isBusy: mode === "pending",
    canStopPlayback: true,
    pendingCommand:
      mode === "pending"
        ? {
            protocolVersion: PROTOCOL_VERSION,
            projectId: snapshot.projectId,
            commandId: "edit-still-running",
            expectedRevision: 0,
            operation: { type: "output.setGain" as const, value: 0.6 },
          }
        : null,
    snapshot: {
      ...snapshot,
      preparingSample: mode === "preparing",
      recoveryRequired: mode === "readonly",
      ...(mode === "opening"
        ? {
            projectFilesStatus: {
              status: "opening" as const,
              action: "open" as const,
            },
          }
        : {}),
      ...(mode === "exporting"
        ? { exportStatus: { status: "rendering" as const, sourceRevision: 0 } }
        : {}),
    },
  };
  vi.spyOn(controller, "getSnapshot").mockReturnValue(current);
  const markup = renderToStaticMarkup(createElement(App, { controller }));
  const stop = markup.match(/<button\b([^>]*)>■ 정지<\/button>/)?.[1];
  expect(stop).toBeDefined();
  expect(stop).not.toContain("disabled");
  controller.dispose();
});
