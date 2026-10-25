#include "bridge-session.h"
#include <cmath>

namespace ayotbi {
namespace {
bool keys(const juce::var &value, std::initializer_list<juce::String> expected) {
  const auto *entry = value.getDynamicObject();
  if (!entry || entry->getProperties().size() != static_cast<int>(expected.size())) return false;
  for (const auto &key : expected) if (!entry->hasProperty(key)) return false;
  return true;
}
bool integer(const juce::var &value, double maximum) {
  if (!value.isInt() && !value.isInt64() && !value.isDouble()) return false;
  const auto number = static_cast<double>(value);
  return std::isfinite(number) && number >= 0 && number <= maximum && std::floor(number) == number;
}
bool identifier(const juce::var &value) { return value.isString() && value.toString().isNotEmpty() && value.toString().length() <= 128; }
}
bool validBranchOperation(const juce::var &operation) {
  const auto type = operation["type"].toString(), candidate = operation["candidateId"].toString();
  if (type == "branch.generate")
    return keys(operation, {"type", "padIndex", "startBar", "barCount", "seed"}) &&
      integer(operation["padIndex"], 15) && integer(operation["startBar"], 7) &&
      integer(operation["barCount"], 8) && static_cast<int>(operation["barCount"]) >= 1 &&
      static_cast<int>(operation["startBar"]) + static_cast<int>(operation["barCount"]) <= 8 && integer(operation["seed"], 4294967295.0);
  if (type == "branch.preview")
    return keys(operation, {"type", "branchId", "candidateId"}) && identifier(operation["branchId"]) &&
      operation["candidateId"].isString() && (candidate == "a" || candidate == "b" || candidate == "c" || (type == "branch.preview" && candidate == "original"));
  if (type == "branch.select") {
    const auto recipe = operation["recipe"];
    return keys(operation, {"type", "branchId", "candidateId", "recipe"}) && identifier(operation["branchId"]) &&
      operation["candidateId"].isString() && (candidate == "a" || candidate == "b" || candidate == "c") &&
      keys(recipe, {"recipeVersion", "seed", "padIndex", "startBar", "barCount", "projectId", "baselineRevision"}) &&
      integer(recipe["recipeVersion"], 1) && static_cast<int>(recipe["recipeVersion"]) == 1 &&
      integer(recipe["seed"], 4294967295.0) && integer(recipe["padIndex"], 15) && integer(recipe["startBar"], 7) &&
      integer(recipe["barCount"], 8) && static_cast<int>(recipe["barCount"]) >= 1 &&
      static_cast<int>(recipe["startBar"]) + static_cast<int>(recipe["barCount"]) <= 8 &&
      identifier(recipe["projectId"]) && integer(recipe["baselineRevision"], 9007199254740991.0);
  }
  return (type == "branch.stopPreview" || type == "branch.cancel") && keys(operation, {"type", "branchId"}) && identifier(operation["branchId"]);
}

Reply BridgeSession::applyBranchCommand(const juce::var &command) {
  if (const auto reply = checkCommandContext(command)) return *reply;
  const auto operation = command["operation"];
  const auto type = operation["type"].toString(), commandId = command["commandId"].toString();
  if (branchComparison) branchComparison->poll();
  if (type == "branch.generate") {
    if (projectRestoring || pendingSampleEditId.isNotEmpty())
      return failure(409, "JOB_RUNNING", juce::String::fromUTF8("소리 준비가 끝난 뒤 후보를 만들어 주세요."));
    if ((branchComparison && branchComparison->running()) || exportStatus["status"].toString() == "rendering")
      return failure(409, "RENDER_RUNNING", juce::String::fromUTF8("진행 중인 렌더가 끝난 뒤 다시 만들어 주세요."));
    SequenceDocument document;
    if (!parseSequence(engine->persistentState()["sequence"], document))
      return failure(409, "SEQUENCE_INVALID", juce::String::fromUTF8("패턴을 읽지 못했습니다."));
    CandidateRequest request{static_cast<int>(operation["padIndex"]), static_cast<int>(operation["startBar"]),
                             static_cast<int>(operation["barCount"]), static_cast<std::uint32_t>(static_cast<juce::int64>(operation["seed"]))};
    const auto guard = engine->checkIntentOperation(object({{"type", "sequence.setStep"}, {"padIndex", request.padIndex}, {"step", request.startBar * 16}, {"velocity", 0}}), {IntentEditSource::Candidate, false, 1});
    if (guard != IntentGuardResult::Allowed) return failure(409, "LOCKED", intentGuardMessage(guard));
    std::array<CandidatePlan, 3> plans;
    std::string error;
    if (!makeCandidatePlans(document, request, plans, error)) return failure(409, "CANDIDATE_INPUT_REQUIRED", juce::String::fromUTF8(error.c_str()));
    engine->stopComparison(); branchPreview.clear();
    branchComparison = std::make_unique<BranchComparison>(request, std::move(plans), projectId, revision);
    try {
      std::array<OfflineRenderInput, 4> inputs;
      for (int index = 0; index < 4; ++index)
        inputs[index] = engine->captureOfflineRender(index == 0 ? juce::var() : branchComparison->operations(juce::String::charToString(static_cast<juce::juce_wchar>('a' + index - 1))));
      if (revision != branchComparison->baselineRevision) {
        branchComparison.reset();
        return failure(409, "REVISION_CONFLICT", juce::String::fromUTF8("후보 준비 중 프로젝트가 바뀌었습니다. 새 후보를 만들어 주세요."));
      }
      const auto prepared = branchComparison->start(std::move(inputs));
      if (prepared.isNotEmpty()) return failure(409, "CANDIDATE_RENDER_FAILED", prepared);
    } catch (const std::exception &error) {
      branchComparison.reset();
      return failure(409, "CANDIDATE_PREPARATION_FAILED", juce::String::fromUTF8(error.what()));
    }
  } else {
    if (!branchComparison || operation["branchId"].toString() != branchComparison->id)
      return failure(409, "CANDIDATE_UNKNOWN", juce::String::fromUTF8("이 후보는 더 이상 준비돼 있지 않습니다. 다시 만들어 주세요."));
    if (type == "branch.cancel" || type == "branch.stopPreview") {
      engine->stopComparison(); branchPreview.clear();
      if (type == "branch.cancel") branchComparison->cancel();
    } else if (type == "branch.preview") {
      const auto audio = branchComparison->audio(operation["candidateId"].toString());
      if (!audio) return failure(409, "CANDIDATE_NOT_READY", juce::String::fromUTF8("실제 오디오 렌더가 끝난 뒤 들어볼 수 있습니다."));
      if (engine->snapshot()["audioDevice"].toString().isEmpty()) return failure(409, "DEVICE_REQUIRED", juce::String::fromUTF8("PC 출력 장치를 연결한 뒤 들어 주세요."));
      engine->startComparison(audio);
      branchPreview = operation["candidateId"].toString();
    } else if (type == "branch.select") {
      if (!branchComparison->ready()) return failure(409, "CANDIDATE_NOT_READY", juce::String::fromUTF8("준비된 후보를 선택해 주세요."));
      if (projectId != branchComparison->projectId || revision != branchComparison->baselineRevision)
        return failure(409, "REVISION_CONFLICT", juce::String::fromUTF8("후보를 만든 뒤 프로젝트가 바뀌었습니다. 최신 상태에서 다시 만들어 주세요."));
      if (storedDocument()["projectProvenance"]["candidateRecipes"].size() >= 4096)
        return failure(409, "RECIPE_LIMIT", "Candidate provenance has reached its storage limit");
      const auto recipe = branchComparison->recipe();
      for (const auto &key : {"recipeVersion", "seed", "padIndex", "startBar", "barCount", "projectId", "baselineRevision"})
        if (operation["recipe"][key] != recipe[key]) return failure(409, "CANDIDATE_RECIPE_MISMATCH", juce::String::fromUTF8("후보의 재현 정보가 다릅니다. 준비한 후보를 다시 선택해 주세요."));
      auto derived = command.clone();
      const auto plan = object({{"format", "ayotbi.ai-plan"}, {"schemaVersion", 1}, {"requestId", juce::Uuid().toString()},
                                {"projectId", projectId}, {"expectedRevision", branchComparison->baselineRevision},
                                {"operations", branchComparison->operations(operation["candidateId"].toString())}});
      derived.getDynamicObject()->setProperty("operation", object({{"type", "project.applyAiPlan"}, {"plan", plan}}));
      const auto reply = applyTrustedPlan(derived, IntentEditSource::Candidate, juce::JSON::toString(command, true));
      if (reply.status == 200 || reply.status == 202) {
        engine->stopComparison(); branchPreview.clear();
        if (reply.body["status"].toString() == "applied") branchComparison->selected();
        else pendingBranchSelection = commandId;
      }
      return reply;
    }
  }
  // Temporary comparison commands never mutate the saved document or revision.
  const auto result = object({{"commandId", commandId}, {"status", "applied"}, {"revision", revision}});
  results[commandId] = result;
  commandBodies[commandId] = juce::JSON::toString(command, true);
  commandLedgerBytes += commandRecordBytes(commandBodies[commandId], result);
  return {200, result};
}
} // namespace ayotbi
