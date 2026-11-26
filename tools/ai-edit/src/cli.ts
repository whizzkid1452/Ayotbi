import { stdin, stdout } from "node:process";
import { createInterface } from "node:readline/promises";
import { parseArgs } from "node:util";

import { withControl } from "./control-client.js";
import { createOpenAiInterpreter, requestText } from "./edit-intent.js";
import { formatReview, inspectEdit, previewIntent } from "./edit-preview.js";

async function main() {
  const { values, positionals } = parseArgs({
    options: { control: { type: "string" }, session: { type: "string" }, help: { type: "boolean" } },
    allowPositionals: true,
  });
  if (values.help) {
    console.log('npm run assist -- --control /path/to/ayotbi-control --session ID "선택한 트랙을 3dB 내려줘"');
    return;
  }

  const executable = values.control;
  const session = values.session;
  if (!executable || !session || positionals.length !== 1)
    throw new Error("제어 CLI 경로, 세션 ID, 한국어 요청 한 문장을 입력해주세요. 사용법은 --help로 볼 수 있습니다.");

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
    } finally {
      terminal?.close();
    }
  } });
}

main().catch((error: unknown) => {
  console.error(error instanceof Error ? error.message : "편집 요청을 처리할 수 없습니다.");
  process.exitCode = 1;
});
