import { evaluationLimits } from "./evaluation-limits.ts";
import { createOpenAiPlanner } from "./openai-planner.ts";
import { aiConfigurationProblem, createAiPlanServer } from "./server.ts";

const config = {
  ...evaluationLimits(process.env),
  origin: process.env.AYOTBI_WEB_ORIGIN ?? "http://localhost:5173",
  appToken: process.env.AYOTBI_AI_APP_TOKEN ?? "",
  apiKey: process.env.OPENAI_API_KEY ?? "",
  model: process.env.AYOTBI_AI_MODEL ?? "",
};
const server = createAiPlanServer({
  config,
  plan: createOpenAiPlanner(config),
  log: (event) => process.stdout.write(`${JSON.stringify(event)}\n`),
});
server.listen(45822, "127.0.0.1", () => {
  process.stdout.write(
    `Ayotbi AI plan API: http://127.0.0.1:45822 (${aiConfigurationProblem(config) || "configured"})\n`,
  );
});
for (const signal of ["SIGINT", "SIGTERM"] as const)
  process.on(signal, () => {
    server.close(() => process.exit(0));
  });
