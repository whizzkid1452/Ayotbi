import { stdin, stdout } from "node:process";
import { createInterface } from "node:readline/promises";
import { parseArgs } from "node:util";

import { withControl } from "./control-client.js";
import { applyApprovedEdit, describeEditError, undoApprovedEdit } from "./edit-approval.js";
import { createOpenAiInterpreter, requestText } from "./edit-intent.js";
import { formatReview, inspectEdit, previewIntent } from "./edit-preview.js";

async function main() {
  const { values, positionals } = parseArgs({
    options: {
      control: { type: "string" },
      session: { type: "string" },
      edit: { type: "boolean" },
      help: { type: "boolean" },
    },
    allowPositionals: true,
  });
  if (values.help) {
    console.log('npm run assist -- --control /path/to/ayotbi-control --session ID [--edit] "선택한 트랙을 3dB 내려줘"');
    return;
  }

  const executable = values.control;
  const session = values.session;
  if (!executable || !session || positionals.length !== 1)
    throw new Error("제어 CLI 경로, 세션 ID, 한국어 요청 한 문장을 입력해주세요. 사용법은 --help로 볼 수 있습니다.");

  if (values.edit && !stdin.isTTY)
    throw new Error("편집을 적용하려면 대화형 터미널에서 실행해주세요.");

  const text = requestText.parse(positionals[0]);
  const interpret = await createOpenAiInterpreter();
  await withControl({ executable, session, run: async (call) => {
    let review = await inspectEdit({ call, interpret, text });
    const terminal = stdin.isTTY ? createInterface({ input: stdin, output: stdout }) : undefined;

    try {
      while (review.kind === "choice") {
        console.log(review.message);
        review.options.forEach(({ label }, index) => console.log(`${index + 1}. ${label}`));
        if (!terminal) return;

        const answer = (await terminal.question("번호를 입력하세요. Enter로 취소합니다. ")).trim();
        if (!answer) return;

        const target = review.options[Number(answer) - 1];
        if (!target) throw new Error("목록에 있는 번호를 선택해주세요.");

        const { choice, operationIndex } = review;
        review = await previewIntent({ call, choice: { ...choice, selected: { ...choice.selected, [operationIndex]: target.id } } });
      }

      console.log(formatReview(review));
      if (!values.edit || !terminal || review.kind !== "preview" || !review.changes.length) return;

      const confirm = (await terminal.question("위 변경을 적용할까요? (y/N) ")).trim().toLowerCase();
      if (confirm !== "y") {
        console.log("편집을 취소했습니다.");
        return;
      }

      const lookup: typeof call = (method, params) => withControl({
        executable, session, run: (reconnectCall) => reconnectCall(method, params),
      });
      const receipt = await applyApprovedEdit({ call, lookup, approval: review.approval });
      console.log(receipt.changedPaths.length ? "편집을 적용했습니다." : "변경할 값이 없습니다.");

      if (!receipt.changedPaths.length) return;

      const undo = (await terminal.question("되돌리려면 u를 입력하세요. Enter로 마칩니다. ")).trim().toLowerCase();
      if (undo === "u") {
        await undoApprovedEdit({ call, receipt });
        console.log("편집을 되돌렸습니다.");
      }
    } finally {
      terminal?.close();
    }
  } });
}

main().catch((error: unknown) => {
  console.error(describeEditError(error));
  process.exitCode = 1;
});
