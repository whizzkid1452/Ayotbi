import { Annotation, END, START, StateGraph } from "@langchain/langgraph";
import { z } from "zod";

import { diagnosticError, diagnosticEvent, diagnosticSpan } from "./diagnostics.js";
import { ControlError, type ControlCall } from "./control-client.js";
import { applyApprovedEdit, describeEditError, receiptSchema, undoApprovedEdit, type EditReceipt } from "./edit-approval.js";
import { type EditIntent, type EditOperation, type InterpretEdit } from "./edit-intent.js";
import { createInterpreter, modelChoice, type ModelChoice } from "./edit-model.js";
import { assistantContextSchema, formatReview, formatValue, matchTargets, previewResolved, readAssistantContext,
  type AssistantContext, type Field, type Review, type Target } from "./edit-preview.js";
import { TaskCheckpoint } from "./task-checkpoint.js";

export const taskRequest = z.discriminatedUnion("action", [
  z.object({ action: z.literal("inspect"), taskId: z.uuid(), text: z.string().trim().min(1).max(1000), model: modelChoice,
    baseline: assistantContextSchema.optional() }),
  z.object({ action: z.literal("restore") }),
  z.object({ action: z.literal("refresh"), taskId: z.uuid() }),
  z.object({ action: z.literal("model"), taskId: z.uuid(), model: modelChoice }),
  z.object({ action: z.literal("choose"), taskId: z.uuid(), operationIndex: z.number().int().nonnegative(), targetId: z.string() }),
  z.object({ action: z.literal("apply"), taskId: z.uuid(), previewId: z.uuid() }),
  z.object({ action: z.literal("cancel"), taskId: z.uuid() }),
  z.object({ action: z.literal("undo"), taskId: z.uuid() }),
  z.object({ action: z.literal("resolve"), taskId: z.uuid(), revision: z.string(), override: z.boolean() }),
]);
type TaskRequest = z.infer<typeof taskRequest>;
type Preview = Extract<Review, { kind: "preview" }>;
type TaskReview = Review | { kind: "conflict"; key: string; message: string };
type Task = {
  id: string;
  text: string;
  model: ModelChoice;
  baseline: AssistantContext | null;
  seen: AssistantContext | null;
  preserved: string[];
  intent: EditIntent | null;
  parsedBy: ModelChoice | null;
  targets: Record<string, string>;
  review: TaskReview | null;
  notice: string;
  pending: Preview["approval"] | null;
  receipt: EditReceipt | null;
  result: "applied" | "no_change" | "cancelled" | "undone" | "unknown" | null;
};

const TaskState = Annotation.Root({ task: Annotation<Task>() });
const fields = { set_gain: "gainDb", adjust_gain: "gainDb", set_mute: "muted", set_solo: "solo" } as const;
const updating = "곡의 최신 상태를 다시 확인하고 있습니다.";
const fieldLabels: Record<Field, string> = { gainDb: "게인", muted: "음소거", solo: "솔로" };

function taskResult(task: Task) {
  const scope = {
    taskId: task.id, model: task.model, text: task.text,
    revision: task.seen?.snapshot.revision, generation: task.seen?.snapshot.generation,
  };
  if (task.result === "applied") return { ...scope, kind: "applied" as const, message: "편집을 적용했습니다.", receipt: task.receipt };
  if (task.result === "unknown")
    return { ...scope, kind: "unknown" as const, message: "이전 적용 결과를 확인할 수 없습니다. 곡의 현재 값을 확인한 뒤 새 요청을 시작해주세요." };
  if (task.result === "cancelled") return { ...scope, kind: "cancelled" as const, message: "AI 작업을 취소했습니다." };
  if (task.result === "no_change") return { ...scope, kind: "no_change" as const, message: "변경할 값이 없습니다." };
  if (task.result === "undone") return { ...scope, kind: "undone" as const, message: "편집을 되돌렸습니다." };
  if (!task.review) return { ...scope, kind: task.notice === updating ? "updating" as const : "error" as const, message: task.notice };
  if (task.review.kind === "conflict") return { ...scope, kind: "conflict" as const, message: task.review.message };
  const { review } = task;
  const message = [task.notice, formatReview(review)].filter(Boolean).join("\n");
  if (review.kind === "preview") return { ...scope, kind: review.kind, message, changes: review.changes, previewId: review.approval.requestId };
  if (review.kind === "choice") return { ...scope, kind: review.kind, message, operationIndex: review.operationIndex, options: review.options };
  return { ...scope, kind: review.kind, message };
}

function changedFields(previous: AssistantContext, current: AssistantContext) {
  const targets = new Map([...current.tracks, ...current.clips].map((target) => [target.path, target]));
  return [...previous.tracks, ...previous.clips].flatMap((before) => {
    const after = targets.get(before.path);
    if (!after) return [];
    return (Object.keys(before.values) as Field[]).filter((field) => before.values[field] !== after.values[field])
      .map((field) => before.path + "/" + field);
  });
}

async function capture({ task, call }: { task: Task; call: ControlCall }): Promise<Task> {
  const current = await readAssistantContext(call);
  if (task.baseline && task.baseline.snapshot.projectId !== current.snapshot.projectId)
    throw new ControlError("wrong_generation", "이 작업에 연결된 곡이 바뀌었습니다.");

  const preserved = task.seen ? [...new Set([...task.preserved, ...changedFields(task.seen, current)])] : [];
  return { ...task, baseline: task.baseline ?? current, seen: current, preserved, review: null, notice: "" };
}

async function reviewTask({ task, call }: { task: Task; call: ControlCall }): Promise<Task> {
  if (!task.intent || task.parsedBy !== task.model || !task.baseline || !task.seen) return task;

  const previous = task.seen;
  task = await capture({ task, call });
  const current = task.seen ?? previous;
  const baseline = task.baseline ?? current;
  const intent = task.intent;
  if (!intent) return task;
  if (intent.kind !== "operations") return { ...task, review: { kind: intent.kind, message: intent.message } };

  const targets = { ...task.targets };
  const resolved: Array<{ operation: EditOperation; target: Target }> = [];
  const preserved: Array<{ key: string; summary: string; label: string }> = [];
  const reading: Array<{ label: string; values: Target["values"] }> = [];
  const removed: string[] = [];
  for (const [index, operation] of intent.operations.entries()) {
    const past = operation.target === "track" ? baseline.tracks : baseline.clips;
    const available = operation.target === "track" ? current.tracks : current.clips;
    const candidates = matchTargets({ operation, snapshot: baseline.snapshot, targets: past });
    if (!targets[index] && candidates.length > 1) {
      const options = candidates.filter(({ id }) => available.some((target) => target.id === id))
        .map(({ id }) => ({ id, label: available.find((target) => target.id === id)?.label ?? id }));
      if (options.length) {
        const labels = options.map(({ id, label }) => ({
          id, label: options.filter((item) => item.label === label).length > 1 ? `${label} (${id})` : label,
        }));
        const choice = { snapshot: current.snapshot, intent, selected: targets };
        return { ...task, targets, review: { kind: "choice", message: "어느 항목을 말씀하셨나요?", operationIndex: index, options: labels, choice } };
      }
      targets[index] = "";
    }

    const id = targets[index] ?? candidates[0]?.id;
    const target = available.find((item) => item.id === id);
    if (!target) {
      const original = past.find((item) => item.id === id);
      if (original) {
        targets[index] = original.id;
        removed.push(original.label);
        continue;
      }

      return { ...task, targets, review: { kind: "clarify",
        message: "처음 요청한 대상을 현재 곡에서 찾을 수 없습니다. 트랙이나 클립을 확인하고 새 요청을 입력해주세요." } };
    }
    targets[index] = target.id;
    if (operation.action === "read") {
      reading.push({ label: target.label, values: target.values });
      continue;
    }

    const field = fields[operation.action];
    const key = target.path + "/" + field;
    if (task.preserved.includes(key)) {
      const value = target.values[field];
      if (value !== undefined)
        preserved.push({ key, label: target.label + " " + fieldLabels[field],
          summary: `${target.label} ${fieldLabels[field]} ${formatValue(value)} 유지` });
      continue;
    }
    resolved.push({ operation, target });
  }

  const removedNotice = removed.length ? "현재 곡에서 사라진 대상 " + [...new Set(removed)].join(", ") : "";
  if (reading.length) return { ...task, targets, notice: removedNotice, review: { kind: "reading", values: reading } };

  const preservedNotice = preserved.length ? "직접 변경한 값을 유지했습니다.\n" + preserved.map(({ summary }) => summary).join("\n") : "";
  const notice = [removedNotice, preservedNotice].filter(Boolean).join("\n");
  const conflict = preserved[0];
  if (!resolved.length) {
    if (conflict)
      return { ...task, targets, review: { kind: "conflict", key: conflict.key,
        message: notice + "\n원래 요청대로 " + conflict.label + "를 다시 조정할까요?" } };

    return { ...task, targets, notice, review: { kind: "clarify", message: "현재 곡에 적용할 대상이 없습니다." } };
  }

  try {
    return { ...task, targets, notice, review: await previewResolved({ ...current, call, resolved }) };
  } catch (error) {
    if (error instanceof ControlError && error.code === "stale_revision")
      return { ...task, targets, notice: updating };
    throw error;
  }
}

function recordGain(task: Task, resultKind: "preview" | "applied" | "undone", revision?: string) {
  const review = task.review;
  if (review?.kind !== "preview") return;

  for (const change of review.changes) {
    if (change.field !== "gainDb" || typeof change.before !== "number" || typeof change.after !== "number") continue;
    const undone = resultKind === "undone";
    diagnosticEvent("edit_gain", {
      result_kind: resultKind, revision,
      gain_before_db: undone ? change.after : change.before,
      gain_after_db: undone ? change.before : change.after,
    });
  }
}

export async function runEditTask({ request, call, lookup, checkpoint, interpreter = createInterpreter }: {
  request: TaskRequest;
  call: ControlCall;
  lookup: ControlCall;
  checkpoint: TaskCheckpoint;
  interpreter?: (model: ModelChoice) => Promise<InterpretEdit>;
}) {
  const graph = new StateGraph(TaskState)
    .addNode("readProject", async ({ task }) => ({ task: await capture({ task, call }) }))
    .addNode("interpretEdit", async ({ task }) => {
      if (task.intent && task.parsedBy === task.model) return { task };
      try {
        const interpret = await interpreter(task.model);
        const intent = await interpret(task.text);
        const oldOperations = task.intent?.operations ?? [];
        const sameTargets = intent.operations.length === oldOperations.length &&
          intent.operations.every((operation, index) => {
            const previous = oldOperations[index];
            return operation.target === previous?.target && operation.reference === previous.reference && operation.name === previous.name;
          });
        if (Object.keys(task.targets).length && intent.kind === "operations" && !sameTargets)
          return { task: { ...task, notice: "선택한 모델에서 편집 대상을 같은 방식으로 확인하지 못했습니다. 기존 모델을 선택하거나 새 요청을 입력해주세요." } };

        return { task: { ...task, intent, parsedBy: task.model } };
      } catch (error) {
        return { task: { ...task, notice: describeEditError(error) } };
      }
    })
    .addNode("previewEdit", async ({ task }) => ({ task: await reviewTask({ task, call }) }))
    .addEdge(START, "readProject")
    .addEdge("readProject", "interpretEdit")
    .addEdge("interpretEdit", "previewEdit")
    .addEdge("previewEdit", END)
    .compile({ checkpointer: checkpoint });

  if (request.action === "inspect")
    await diagnosticSpan({ stage: "checkpoint_write", run: () => checkpoint.start(request.taskId) });

  const id = checkpoint.threadId;
  if (!id) return { kind: "idle" as const, message: "트랙이나 오디오 클립의 게인을 조회하거나 편집을 미리 보세요." };
  diagnosticEvent("task_link", { task_id: id });
  const config = { configurable: { thread_id: id }, durability: "sync" as const };
  const save = (task: Task) => graph.updateState(config, { task }, "previewEdit");
  const state = await diagnosticSpan({ stage: "checkpoint_read", run: () => graph.getState(config) });
  let task = state.values.task as Task | undefined;
  if (request.action === "inspect") {
    const baseline = request.baseline ?? null;
    task = { id, text: request.text, model: request.model, baseline, seen: baseline, preserved: [], intent: null,
      parsedBy: null, targets: {}, review: null, notice: "", pending: null, receipt: null, result: null };
    await save(task);
  }
  if (!task) return { kind: "idle" as const, message: "새 AI 편집 요청을 입력해주세요." };
  if ("taskId" in request && request.taskId !== task.id)
    throw new ControlError("task_changed", "이미 다른 AI 작업이 열려 있습니다.");

  if (task.pending) {
    task = await reconcileTask(task, lookup);
    await save(task);
  }
  if (request.action === "undo" && task.result === "applied" && task.receipt) {
    const previous = task.receipt;
    const receipt = await diagnosticSpan({ stage: "edit_undo", run: () => undoApprovedEdit({ call, receipt: previous }) });
    task = { ...task, result: "undone" };
    recordGain(task, "undone", receipt.revision);
    await save(task);
  }
  if (task.result) return taskResult(task);

  if (request.action === "resolve" && task.review?.kind === "conflict" && task.seen?.snapshot.revision === request.revision) {
    const { snapshot } = await readAssistantContext(call);
    if (snapshot.generation === task.seen.snapshot.generation && snapshot.revision === request.revision) {
      const key = task.review.key;
      task = request.override ? { ...task, preserved: task.preserved.filter((field) => field !== key) }
        : { ...task, result: "no_change", review: null };
      await save(task);
      if (task.result) return taskResult(task);
    }
  }

  if (request.action === "cancel") {
    task = { ...task, result: "cancelled", review: null };
    await save(task);
    return taskResult(task);
  }

  if (request.action === "model") {
    task = { ...task, model: request.model };
    await save(task);
  }

  if (request.action === "choose") {
    const review = task.review;
    const selected = review?.kind === "choice" && review.operationIndex === request.operationIndex &&
      review.options.some((option) => option.id === request.targetId);
    if (!selected) throw new ControlError("invalid_target", "현재 미리보기에서 제시된 대상을 선택해주세요.");

    task = { ...task, targets: { ...task.targets, [request.operationIndex]: request.targetId } };
    await save(task);
  }

  if (request.action === "apply") {
    const preview = task.review?.kind === "preview" ? task.review : null;
    if (preview?.changes.length && preview.approval.requestId === request.previewId) {
      const current = await readAssistantContext(call);
      if (current.snapshot.projectId !== task.seen?.snapshot.projectId)
        throw new ControlError("wrong_generation", "이 작업에 연결된 곡이 바뀌었습니다.");

      if (current.snapshot.revision === preview.approval.baseRevision && current.snapshot.generation === preview.approval.generation) {
        const applying = { ...task, pending: preview.approval };
        await save(applying);
        try {
          const receipt = await diagnosticSpan({
            stage: "edit_apply", run: () => applyApprovedEdit({ call, lookup, approval: preview.approval }),
            summarize: (value) => ({ revision: value.revision, result_kind: value.changedPaths.length ? "applied" : "no_change" }),
          });
          task = { ...task, receipt, pending: null, result: receipt.changedPaths.length ? "applied" : "no_change" };
          if (task.result === "applied") recordGain(task, "applied", receipt.revision);
          await save(task);
          return taskResult(task);
        } catch (error) {
          if (!(error instanceof ControlError) || !["stale_revision", "wrong_generation", "preview_required"].includes(error.code)) {
            if (!(error instanceof ControlError) || ["outcome_unknown", "connection_lost", "invalid_response"].includes(error.code)) {
              task = await reconcileTask(applying, lookup);
              await save(task);
              return taskResult(task);
            }
            await save({ ...task, pending: null });
            throw error;
          }
          await save(task);
        }
      }
    }
  }

  for (let attempt = 0; attempt < 2; attempt++) {
    const current: Task = task;
    const next = await diagnosticSpan<{ task: Task }>({
      stage: "edit_review", fields: { attempt: attempt + 1 }, run: () => graph.invoke({ task: current }, config),
    });
    task = next.task;
    if (task.review || task.notice !== updating) break;
  }
  const response = taskResult(task);
  if (response.kind === "preview") recordGain(task, "preview", response.revision);
  if (request.action === "apply" && response.kind === "preview")
    return { ...response, message: "곡 또는 미리보기가 바뀌었습니다. 새 편집안을 확인해주세요.\n" + response.message };
  return response;
}

async function reconcileTask(task: Task, lookup: ControlCall): Promise<Task> {
  const pending = task.pending;
  if (!pending) return task;

  try {
    const { generation, requestId } = pending;
    const receipt = await diagnosticSpan({
      stage: "edit_reconcile", run: async () => receiptSchema.parse(await lookup("edit.result", { generation, requestId })),
      summarize: (value) => ({ revision: value.revision, result_kind: value.changedPaths.length ? "applied" : "no_change" }),
    });
    if (receipt.changedPaths.length) recordGain(task, "applied", receipt.revision);
    return { ...task, receipt, pending: null, result: receipt.changedPaths.length ? "applied" : "no_change" };
  } catch (error) {
    if (error instanceof ControlError && !["outcome_unknown", "wrong_generation", "unknown_request"].includes(error.code))
      throw error;
    diagnosticEvent("edit_outcome", { result_kind: "unknown" }, "unknown", diagnosticError(error).error_code);
    return { ...task, pending: null, result: "unknown" };
  }
}
