import { readFileSync } from "node:fs";
import { parseArgs } from "node:util";
import { z } from "zod";

import { type ControlCall, withControl } from "./control-client.js";
import { applyApprovedEdit, describeEditError, receiptSchema, undoApprovedEdit } from "./edit-approval.js";
import { createOpenAiInterpreter, requestText } from "./edit-intent.js";
import { approvalSchema, choiceSchema, formatReview, inspectEdit, previewIntent } from "./edit-preview.js";

const desktopRequest = z.discriminatedUnion("action", [
  z.object({ action: z.literal("inspect"), text: requestText }),
  z.object({ action: z.literal("choose"), choice: choiceSchema, operationIndex: z.number().int().nonnegative(), targetId: z.string() }),
  z.object({ action: z.literal("apply"), approval: approvalSchema }),
  z.object({ action: z.literal("undo"), receipt: receiptSchema }),
]);

async function main() {
  const { values } = parseArgs({ options: { control: { type: "string" }, session: { type: "string" } } });
  if (!values.control || !values.session)
    throw new Error("어엿비 제어 경로와 세션이 필요합니다.");

  const request = desktopRequest.parse(JSON.parse(readFileSync(0, "utf8")));
  const executable = values.control;
  const session = values.session;
  const run = <T>(action: (call: ControlCall) => Promise<T>) => withControl({ executable, session, run: action });

  const response = await run(async (call) => {
    if (request.action === "apply") {
      const lookup: ControlCall = (method, params) => run((reconnected) => reconnected(method, params));
      const receipt = await applyApprovedEdit({ call, lookup, approval: request.approval });
      return receipt.changedPaths.length
        ? { kind: "applied", message: "편집을 적용했습니다.", receipt }
        : { kind: "no_change", message: "변경할 값이 없습니다." };
    }

    if (request.action === "undo") {
      await undoApprovedEdit({ call, receipt: request.receipt });
      return { kind: "undone", message: "편집을 되돌렸습니다." };
    }

    const review = request.action === "inspect"
      ? await inspectEdit({ call, interpret: await createOpenAiInterpreter(), text: request.text })
      : await previewIntent({ call, choice: {
        ...request.choice,
        selected: { ...request.choice.selected, [request.operationIndex]: request.targetId },
      } });
    return { ...review, message: formatReview(review) };
  });
  console.log(JSON.stringify(response));
}

main().catch((error: unknown) => {
  console.log(JSON.stringify({ kind: "error", message: describeEditError(error) }));
});
