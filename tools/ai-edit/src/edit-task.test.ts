import assert from "node:assert/strict";
import { randomUUID } from "node:crypto";
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { test } from "node:test";

import { ControlError, type ControlCall } from "./control-client.js";
import { type EditIntent } from "./edit-intent.js";
import { type ModelChoice } from "./edit-model.js";
import { runEditTask, taskRequest } from "./edit-task.js";
import { TaskCheckpoint } from "./task-checkpoint.js";

const lowerVocals: EditIntent = { kind: "operations", message: "", operations: ["리드", "코러스"].map((name) => ({
  action: "adjust_gain", target: "track", reference: "named", name, value: -3,
})) };

function fixture() {
  const directory = mkdtempSync(join(tmpdir(), "ayotbi-task-"));
  const database = join(directory, "tasks.sqlite3");
  const track = (name: string, gainDb: number) => ({ name, gainDb, muted: false, solo: false });
  const tracks: Record<string, ReturnType<typeof track>> = { lead: track("리드", -6), chorus: track("코러스", -10) };
  const taskId = randomUUID();
  let revision = 1;
  let generation = "initial";
  let prepared: { requestId: string; commands: Array<{ args: { trackId: string; gainDb: number } }> } | undefined;
  let receipt: object | undefined;
  let applyCount = 0;
  let hideReceipt = false;
  let duringInterpret: () => void = () => {};
  let beforePrepare: () => void = () => {};
  const models: ModelChoice[] = [];
  const call: ControlCall = async (method, params) => {
    if (method === "context.get") return {
      projectId: "song", commandVersion: 1, generation, revision: String(revision), selectedTrackId: "lead", selectedClipIds: [],
      data: { tracks: structuredClone(tracks), audioClips: {} },
    };
    if (method === "edit.preview") {
      const approval = params as typeof prepared & { generation: string; baseRevision: string; prepare: boolean };
      if (approval.prepare) beforePrepare();
      if (approval.baseRevision !== String(revision)) throw new ControlError("stale_revision", "Changed");
      if (approval.prepare) {
        prepared = approval;
        return { ok: true, changesTruncated: false, prepared: { requestId: approval.requestId, generation, ticket: "ticket" } };
      }
      return { ok: true, changesTruncated: false, changes: approval.commands.map(({ args }) => ({
        path: "tracks/" + args.trackId, before: { gainDb: tracks[args.trackId]?.gainDb }, after: { gainDb: args.gainDb },
      })) };
    }
    if (method === "edit.result") {
      if (hideReceipt || !receipt) throw new ControlError("outcome_unknown", "No receipt");
      return receipt;
    }
    assert.equal(method, "edit.apply");
    assert.ok(prepared);
    for (const { args } of prepared.commands) tracks[args.trackId]!.gainDb = args.gainDb;
    receipt = { ok: true, requestId: prepared.requestId, generation, revision: String(++revision),
      changedPaths: prepared.commands.map(({ args }) => "tracks/" + args.trackId) };
    applyCount++;
    if (hideReceipt) throw new ControlError("connection_lost", "Lost apply reply");
    return receipt;
  };

  const run = async (input: object) => {
    const checkpoint = new TaskCheckpoint(database);
    try {
      return await runEditTask({ request: taskRequest.parse(input), call, lookup: call, checkpoint, interpreter: async (model) => {
        models.push(model);
        return async () => { duringInterpret(); return lowerVocals; };
      } });
    } finally {
      checkpoint.close();
    }
  };

  return {
    taskId, run, tracks, database, models, applies: () => applyCount, loseReceipt: () => { hideReceipt = true; },
    start: (baseline?: unknown) => run({ action: "inspect", taskId, model: "auto", text: "리드와 코러스를 3dB 내려줘", baseline }),
    snapshot: () => call("context.get", { section: "assistant" }),
    change: (callback: () => void) => { callback(); revision++; },
    duringInterpret: (callback: () => void) => { duringInterpret = callback; },
    beforePrepare: (callback: () => void) => { beforePrepare = callback; },
    reopen: () => { generation = "reopened"; revision = 0; },
    cleanup: () => rmSync(directory, { recursive: true, force: true }),
  };
}

test("manual gain during interpretation is preserved and the other target continues", async (t) => {
  const f = fixture();
  t.after(f.cleanup);
  f.duringInterpret(() => f.change(() => { f.tracks.lead!.gainDb = -4; }));
  const preview = await f.start();
  assert.equal(preview.kind, "preview");
  assert.match(preview.message, /리드 게인 -4 dB 유지/);
  assert.deepEqual(preview.changes, [{ label: "코러스", field: "gainDb", before: -10, after: -13 }]);
  const applied = await f.run({ action: "apply", taskId: f.taskId, previewId: preview.previewId });
  assert.equal(applied.kind, "applied");
  assert.equal(f.tracks.lead?.gainDb, -4);
  assert.equal(f.tracks.chorus?.gainDb, -13);
  assert.equal((await f.run({ action: "apply", taskId: f.taskId, previewId: preview.previewId })).kind, "applied");
  assert.equal(f.applies(), 1);
});

test("approval from an old revision creates a new preview and does not apply", async (t) => {
  const f = fixture();
  t.after(f.cleanup);
  const old = await f.start();
  assert.equal(old.kind, "preview");
  f.change(() => { f.tracks.lead!.gainDb = -4; });
  const fresh = await f.run({ action: "apply", taskId: f.taskId, previewId: old.previewId });
  assert.equal(fresh.kind, "preview");
  assert.match(fresh.message, /새 편집안/);
  assert.notEqual(fresh.previewId, old.previewId);
  assert.equal(f.applies(), 0);
});

test("reopening the same song and switching the model keeps stable targets and manual edits", async (t) => {
  const f = fixture();
  t.after(f.cleanup);
  await f.start();
  f.reopen();
  f.change(() => { f.tracks.lead!.gainDb = -4; f.tracks.chorus!.name = "새 코러스"; });
  const restored = await f.run({ action: "restore" });
  assert.equal(restored.kind, "preview");
  assert.equal(restored.taskId, f.taskId);
  assert.equal(restored.generation, "reopened");
  assert.match(restored.message, /새 코러스/);
  const switched = await f.run({ action: "model", taskId: f.taskId, model: "claude" });
  assert.equal(switched.kind, "preview");
  assert.match(switched.message, /리드 게인 -4 dB 유지/);
  assert.deepEqual(f.models, ["auto", "claude"]);
});

test("a deleted track cannot be replaced by a new track with the old name", async (t) => {
  const f = fixture();
  t.after(f.cleanup);
  await f.start();
  f.change(() => {
    f.tracks.other = { ...f.tracks.lead! };
    delete f.tracks.lead;
  });
  const result = await f.run({ action: "refresh", taskId: f.taskId });
  assert.equal(result.kind, "preview");
  assert.match(result.message, /사라진 대상 리드/);
  assert.deepEqual(result.changes, [{ label: "코러스", field: "gainDb", before: -10, after: -13 }]);
  assert.equal(f.applies(), 0);
});

test("an uncertain application stays blocked when the native receipt is unavailable", async (t) => {
  const f = fixture();
  t.after(f.cleanup);
  const preview = await f.start();
  assert.equal(preview.kind, "preview");
  f.loseReceipt();
  const applied = await f.run({ action: "apply", taskId: f.taskId, previewId: preview.previewId });
  assert.equal(applied.kind, "unknown");
  f.reopen();
  assert.equal((await f.run({ action: "restore" })).kind, "unknown");
  assert.equal(f.applies(), 1);
});

test("a manual edit racing the native prepare call invalidates approval", async (t) => {
  const f = fixture();
  t.after(f.cleanup);
  const old = await f.start();
  assert.equal(old.kind, "preview");
  f.beforePrepare(() => f.change(() => { f.tracks.lead!.gainDb = -4; }));
  const rebuilt = await f.run({ action: "apply", taskId: f.taskId, previewId: old.previewId });
  assert.equal(rebuilt.kind, "preview");
  assert.match(rebuilt.message, /리드 게인 -4 dB 유지/);
  assert.equal(f.applies(), 0);
});

test("overriding a fully conflicting manual edit requires a separate new approval", async (t) => {
  const f = fixture();
  t.after(f.cleanup);
  await f.start();
  f.change(() => { f.tracks.lead!.gainDb = -4; f.tracks.chorus!.gainDb = -8; });
  const conflict = await f.run({ action: "refresh", taskId: f.taskId });
  assert.equal(conflict.kind, "conflict");
  assert.match(conflict.message, /리드 게인/);
  const preview = await f.run({ action: "resolve", taskId: f.taskId, revision: conflict.revision, override: true });
  assert.equal(preview.kind, "preview");
  assert.deepEqual(preview.changes, [{ label: "리드", field: "gainDb", before: -4, after: -7 }]);
  assert.equal(f.applies(), 0);
});


test("the click-time snapshot catches a manual edit before the worker starts", async (t) => {
  const f = fixture();
  t.after(f.cleanup);
  const baseline = await f.snapshot();
  f.change(() => { f.tracks.lead!.gainDb = -4; });
  const preview = await f.start(baseline);
  assert.equal(preview.kind, "preview");
  assert.match(preview.message, /리드 게인 -4 dB 유지/);
  assert.deepEqual(preview.changes.map(({ label }) => label), ["코러스"]);
});
