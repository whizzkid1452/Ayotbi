import assert from "node:assert/strict";
import { execFile, spawn, type ChildProcess } from "node:child_process";
import { randomUUID } from "node:crypto";
import { once } from "node:events";
import { mkdtemp, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { test } from "node:test";
import { setTimeout as wait } from "node:timers/promises";
import { promisify } from "node:util";
import { z } from "zod";

import { ControlError, type ControlCall, withControl } from "./control-client.js";
import { applyApprovedEdit, undoApprovedEdit } from "./edit-approval.js";
import { type EditIntent } from "./edit-intent.js";
import { inspectEdit, snapshotSchema } from "./edit-preview.js";
import { runEditTask, taskRequest } from "./edit-task.js";
import { TaskCheckpoint } from "./task-checkpoint.js";

const execute = promisify(execFile);
const binary = process.env.AYOTBI_TEST_APP;
const control = process.env.AYOTBI_TEST_CONTROL;
const changeGain: EditIntent = { kind: "operations", message: "", operations: [{
  action: "adjust_gain", target: "track", reference: "selected", name: null, value: -3,
}] };

async function stop(child: ChildProcess) {
  if (child.exitCode !== null || child.signalCode !== null) return;

  const exited = once(child, "exit");
  child.kill();
  await exited;
}

test("an unavailable receipt reports uncertainty without replaying the edit", async () => {
  const approval = {
    generation: "demo", baseRevision: "1", commandVersion: 1,
    requestId: "b769dd33-d7f8-4df6-8a2c-4671641e2a90", commands: [],
  };
  const methods: string[] = [];
  const call: ControlCall = async (method) => {
    methods.push(method);
    if (method === "edit.preview")
      return { ok: true, changesTruncated: false, prepared: { generation: approval.generation, requestId: approval.requestId, ticket: "ticket" } };

    throw new ControlError("connection_lost", "Disconnected");
  };
  const lookup: ControlCall = async (method) => {
    methods.push(method);
    throw new ControlError("session_unavailable", "App was closed");
  };

  await assert.rejects(applyApprovedEdit({ call, lookup, approval }), { code: "outcome_unknown" });
  assert.deepEqual(methods, ["edit.preview", "edit.apply", "edit.result"]);
});

test("desktop approval, conflict, group undo, and lost reply", { skip: !binary || !control, timeout: 45_000 }, async () => {
  assert.ok(binary && control);
  const directory = await mkdtemp(join(tmpdir(), "ayotbi-ai-edit-"));
  const previous = process.env.AYOTBI_CONTROL_DIR;
  process.env.AYOTBI_CONTROL_DIR = join(directory, "sessions");
  const env = { ...process.env };
  delete env.OPENAI_API_KEY;
  const app = spawn(binary, ["--control", "--control-test-instance", "--workspace", join(directory, "demo"), "--demo"], {
    env, stdio: "ignore",
  });
  let launchError: Error | undefined;
  app.once("error", (error) => { launchError = error; });

  try {
    const sessionSchema = z.array(snapshotSchema.extend({ instanceId: z.string(), busy: z.boolean() }));
    let session: string | undefined;
    const deadline = Date.now() + 15_000;
    while (!session && Date.now() < deadline) {
      if (launchError) throw launchError;

      const { stdout } = await execute(control, ["sessions"], { env });
      session = sessionSchema.parse(JSON.parse(stdout)).find((candidate) => !candidate.busy)?.instanceId;
      if (!session) await wait(100);
    }
    assert.ok(session, "desktop control session available");
    const run = <T>(action: (call: ControlCall) => Promise<T>) => withControl({ executable: control, session, run: action });
    const lookup: ControlCall = (method, params) => run((call) => call(method, params));

    await run(async (call) => {
      const tracked = snapshotSchema.extend({
        data: z.record(z.string(), z.object({ gainDb: z.number(), muted: z.boolean() })),
      });
      const readTracks = async () => tracked.parse(await call("context.get", { section: "tracks" }));
      const before = await readTracks();
      const id = Object.keys(before.data)[0];
      assert.ok(id);
      const original = before.data[id];
      assert.ok(original);

      await call("operation.invoke", {
        name: "workspace.select_track", args: { trackId: id }, generation: before.generation,
        baseRevision: before.revision, commandVersion: before.commandVersion, requestId: "initial-selection",
      });
      const inspect = (intent: EditIntent = changeGain) => inspectEdit({ call,
        text: "선택한 트랙을 3dB 내려줘", interpret: async () => intent });

      const cancelled = await inspect();
      assert.equal(cancelled.kind, "preview");
      assert.deepEqual((await readTracks()).data[id], original);
      assert.equal((await readTracks()).revision, before.revision);

      const muting: EditIntent = { ...changeGain, operations: [...changeGain.operations, {
        action: "set_mute", target: "track", reference: "selected", name: null, value: !original.muted,
      }] };
      const approved = await inspect(muting);
      assert.equal(approved.kind, "preview");
      assert.equal(approved.changes.length, 2);

      let applyCount = 0;
      const loseReply: ControlCall = async (method, params) => {
        const reply = await call(method, params);
        if (method !== "edit.apply") return reply;

        ++applyCount;
        throw new ControlError("outcome_unknown", "Injected lost reply after the app commits");
      };
      const receipt = await applyApprovedEdit({ call: loseReply, lookup, approval: approved.approval });
      const after = await readTracks();
      assert.equal(applyCount, 1);
      assert.equal(after.revision, receipt.revision);
      assert.deepEqual(after.data[id], { gainDb: original.gainDb - 3, muted: !original.muted });
      assert.deepEqual(await applyApprovedEdit({ call, lookup, approval: approved.approval }), receipt);
      await assert.rejects(applyApprovedEdit({ call, lookup, approval: cancelled.approval }), { code: "stale_revision" });

      await undoApprovedEdit({ call, receipt });
      assert.deepEqual((await readTracks()).data[id], original);
      await assert.rejects(undoApprovedEdit({ call, receipt }), { code: "stale_revision" });

      const taskId = randomUUID();
      const taskDatabase = join(directory, "task.sqlite3");
      const manualGain = original.gainDb > -59 ? original.gainDb - 1 : original.gainDb + 1;
      const runTask = async (input: object) => {
        const checkpoint = new TaskCheckpoint(taskDatabase);
        try {
          return await runEditTask({ request: taskRequest.parse(input), call, lookup, checkpoint, interpreter: async () => async () => {
            const current = await readTracks();
            await applyApprovedEdit({ call, lookup, approval: {
              generation: current.generation, baseRevision: current.revision, commandVersion: current.commandVersion,
              requestId: randomUUID(), commands: [{ name: "track.set_gain", args: { trackId: id, gainDb: manualGain } }],
            } });
            return muting;
          } });
        } finally {
          checkpoint.close();
        }
      };

      const updated = await runTask({ action: "inspect", taskId, model: "gpt", text: "선택한 트랙을 3dB 내리고 음소거해줘" });
      assert.equal(updated.kind, "preview");
      assert.match(updated.message, /직접 변경한 값을 유지/);
      assert.deepEqual(updated.changes.map(({ field }) => field), ["muted"]);
      const restored = await runTask({ action: "restore" });
      assert.equal(restored.kind, "preview");
      assert.equal(restored.taskId, taskId);
      assert.equal((await runTask({ action: "apply", taskId, previewId: restored.previewId })).kind, "applied");
      assert.deepEqual((await readTracks()).data[id], { gainDb: manualGain, muted: !original.muted });
      assert.equal((await runTask({ action: "undo", taskId })).kind, "undone");
      assert.deepEqual((await readTracks()).data[id], { gainDb: manualGain, muted: original.muted });
    });
  } finally {
    if (!launchError) await stop(app);
    await rm(directory, { recursive: true, force: true });
    if (previous === undefined) delete process.env.AYOTBI_CONTROL_DIR;
    else process.env.AYOTBI_CONTROL_DIR = previous;
  }
});
