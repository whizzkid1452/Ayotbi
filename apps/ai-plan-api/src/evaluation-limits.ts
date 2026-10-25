export function evaluationLimits(
  environment: Record<string, string | undefined>,
) {
  const requestText = environment.AYOTBI_AI_MAX_REQUESTS ?? "100";
  const budgetText = environment.AYOTBI_AI_BUDGET_USD ?? "1";
  const maximumRequests = Number(requestText);
  const maximumBudgetUsd = Number(budgetText);
  if (
    !/^\d{1,3}$/.test(requestText) ||
    !Number.isInteger(maximumRequests) ||
    maximumRequests < 1 ||
    maximumRequests > 150 ||
    !/^(?:\d{1,2})(?:\.\d{1,4})?$/.test(budgetText) ||
    !Number.isFinite(maximumBudgetUsd) ||
    maximumBudgetUsd < 0.1 ||
    maximumBudgetUsd > 15
  )
    throw new Error("AI_EVALUATION_LIMIT_CONFIGURATION");
  return { maximumRequests, maximumBudgetUsd };
}
