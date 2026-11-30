import { randomUUID } from "node:crypto";
import { z } from "zod";

import { ControlError, type ControlCall } from "./control-client.js";
import { approvalSchema, snapshotSchema } from "./edit-preview.js";

const ticketSchema = z.object({ generation: z.string(), requestId: z.uuid(), ticket: z.string() });
const preparedSchema = z.object({
  ok: z.literal(true),
  changesTruncated: z.literal(false),
  prepared: ticketSchema,
});

export const receiptSchema = z.object({
  ok: z.literal(true),
  generation: z.string(),
  requestId: z.uuid(),
  revision: z.string().regex(/^\d+$/),
  changedPaths: z.array(z.string()),
});

type Approval = z.infer<typeof approvalSchema>;
export type EditReceipt = z.infer<typeof receiptSchema>;
const ambiguousCodes = new Set(["outcome_unknown", "connection_lost", "invalid_response"]);

function errorCode(error: unknown) {
  return error instanceof ControlError ? error.code : undefined;
}

async function readReceipt({ lookup, generation, requestId }: {
  lookup: ControlCall;
  generation: string;
  requestId: string;
}) {
  try {
    return receiptSchema.parse(await lookup("edit.result", { generation, requestId }));
  } catch (error) {
    const code = errorCode(error);
    if (code && !ambiguousCodes.has(code) && code !== "session_unavailable") throw error;

    throw new ControlError("outcome_unknown", "편집 결과를 확인할 수 없습니다. 곡의 현재 상태를 확인해주세요.");
  }
}

export async function applyApprovedEdit({ call, lookup, approval }: {
  call: ControlCall;
  lookup: ControlCall;
  approval: Approval;
}): Promise<EditReceipt> {
  // Revalidate the exact request displayed at the approved revision before acquiring a ticket.
  let ticket: z.infer<typeof ticketSchema>;
  try {
    ticket = preparedSchema.parse(await call("edit.preview", { ...approval, prepare: true })).prepared;
  } catch (error) {
    if (errorCode(error) !== "request_id_conflict") throw error;

    return readReceipt({ lookup, generation: approval.generation, requestId: approval.requestId });
  }

  if (ticket.generation !== approval.generation || ticket.requestId !== approval.requestId)
    throw new ControlError("invalid_response", "미리보기와 적용 티켓이 일치하지 않습니다.");

  try {
    return receiptSchema.parse(await call("edit.apply", ticket));
  } catch (error) {
    const code = errorCode(error);
    if (code && !ambiguousCodes.has(code)) throw error;

    return readReceipt({ lookup, generation: ticket.generation, requestId: ticket.requestId });
  }
}

export async function undoApprovedEdit({ call, receipt }: { call: ControlCall; receipt: EditReceipt }): Promise<EditReceipt> {
  const current = snapshotSchema.parse(await call("context.get", { section: "summary" }));
  if (current.generation !== receipt.generation || current.revision !== receipt.revision)
    throw new ControlError("stale_revision", "곡이 바뀌었습니다. 필요하면 어엿비의 실행 취소 이력을 확인해주세요.");
  if (!receipt.changedPaths.length)
    throw new ControlError("no_change", "되돌릴 변경이 없습니다.");

  return receiptSchema.parse(await call("edit.undo", {
    generation: current.generation,
    baseRevision: current.revision,
    commandVersion: current.commandVersion,
    requestId: randomUUID(),
  }));
}

export function describeEditError(error: unknown) {
  if (error instanceof ControlError) {
    if (error.code === "stale_revision" || error.code === "wrong_generation")
      return "곡의 상태가 바뀌었습니다. 현재 상태에서 다시 요청해주세요.";
    return error.message;
  }
  if (error instanceof z.ZodError)
    return error.issues[0]?.code === "custom" ? error.issues[0].message : "편집 요청 또는 응답의 형식을 확인해주세요.";

  return error instanceof Error ? error.message : "편집 요청을 처리할 수 없습니다.";
}
