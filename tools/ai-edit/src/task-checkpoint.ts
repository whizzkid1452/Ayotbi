import { chmodSync, mkdirSync } from "node:fs";
import { dirname } from "node:path";
import { DatabaseSync } from "node:sqlite";
import { deserialize, serialize } from "node:v8";
import { MemorySaver } from "@langchain/langgraph";

import { diagnosticSpan } from "./diagnostics.js";
import { ControlError } from "./control-client.js";

// Persist the LangGraph checkpoint and pending writes together. The version check
// fences workers from two windows using the same workspace, including after panel close.
export class TaskCheckpoint extends MemorySaver {
  private readonly database: DatabaseSync;
  private readonly lease: DatabaseSync;
  private version: number;
  threadId: string | null;

  constructor(path: string) {
    super();
    mkdirSync(dirname(path), { recursive: true, mode: 0o700 });
    const leasePath = path + ".lease";
    this.lease = new DatabaseSync(leasePath);
    try {
      chmodSync(leasePath, 0o600);
      this.lease.exec("PRAGMA busy_timeout = 2000; BEGIN IMMEDIATE");
    } catch (error) {
      this.lease.close();
      if (error instanceof Error && "errcode" in error && error.errcode === 5)
        throw new ControlError("task_busy", "다른 창에서 이 AI 작업을 처리 중입니다. 잠시 후 다시 시도해주세요.");
      throw error;
    }

    let database: DatabaseSync | undefined;
    try {
      database = new DatabaseSync(path);
      this.database = database;
      chmodSync(path, 0o600);
      this.database.exec(`
        PRAGMA busy_timeout = 1500;
        CREATE TABLE IF NOT EXISTS active_task (
          id INTEGER PRIMARY KEY CHECK (id = 1), version INTEGER NOT NULL,
          thread_id TEXT, checkpoint BLOB
        );
        INSERT OR IGNORE INTO active_task VALUES (1, 0, NULL, NULL);
      `);
      const row = this.database.prepare("SELECT version, thread_id, checkpoint FROM active_task WHERE id = 1").get();
      if (!row || typeof row.version !== "number") throw new Error("AI 작업 저장소를 읽을 수 없습니다.");

      this.version = row.version;
      this.threadId = typeof row.thread_id === "string" ? row.thread_id : null;
      if (row.checkpoint instanceof Uint8Array) {
        const saved = deserialize(row.checkpoint) as Pick<MemorySaver, "storage" | "writes">;
        this.storage = saved.storage;
        this.writes = saved.writes;
      }
    } catch (error) {
      try {
        database?.close();
      } finally {
        this.lease.close();
      }
      throw error;
    }
  }

  start(threadId: string) {
    this.threadId = threadId;
    this.storage = {};
    this.writes = {};
    this.save();
  }

  override async put(...args: Parameters<MemorySaver["put"]>) {
    const config = await super.put(...args);
    await diagnosticSpan({ stage: "checkpoint_write", run: () => this.save() });
    return config;
  }

  override async putWrites(...args: Parameters<MemorySaver["putWrites"]>) {
    await super.putWrites(...args);
    await diagnosticSpan({ stage: "checkpoint_write", run: () => this.save() });
  }

  close() {
    try {
      this.database.close();
    } finally {
      this.lease.close();
    }
  }

  private save() {
    const checkpoint = serialize({ storage: this.storage, writes: this.writes });
    const result = this.database.prepare(`
      UPDATE active_task SET version = version + 1, thread_id = ?, checkpoint = ?
      WHERE id = 1 AND version = ?
    `).run(this.threadId, checkpoint, this.version);
    if (result.changes !== 1)
      throw new ControlError("task_changed", "다른 창에서 AI 작업이 변경됐습니다. 패널을 다시 열어주세요.");

    this.version++;
  }
}
