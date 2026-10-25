#include "bridge-session.h"
#include "../ai-plan/ai-plan.h"

namespace ayotbi {
struct AiPlanWork {
  juce::var command, previous, sampleTarget;
  juce::String body, sourceProjectId, error;
  juce::int64 sourceRevision = 0;
  IntentEditSource source = IntentEditSource::Ai;
  std::vector<juce::var> operations;
  bool sampleChanged = false, sequenceChanged = false;
  PreparedSample nextSample, previousSample;
  std::unique_ptr<PreparedSequence> nextSequence, previousSequence;
};

Reply BridgeSession::applyTrustedPlan(const juce::var &command, IntentEditSource source,
                                      const juce::String &originalBody) {
  if (source != IntentEditSource::Ai && source != IntentEditSource::Candidate)
    return failure(403, "INVALID_PLAN_SOURCE", juce::String::fromUTF8("허용된 계획 실행 경로가 아닙니다."));
  if (!isValidCommand(command) || command["operation"]["type"].toString() != "project.applyAiPlan")
    return failure(400, "INVALID_AI_PLAN", juce::String::fromUTF8("허용된 편집 계획이 필요합니다."));
  if (const auto reply = checkCommandContext(command, originalBody)) return *reply;
  const auto id = command["commandId"].toString();
  const auto body = originalBody.isEmpty() ? juce::JSON::toString(command, true) : originalBody;
  if (deviceStarting || projectRestoring || pendingSampleEditId.isNotEmpty() || packageBusy || chooserOpen || exportJob)
    return failure(409, "JOB_RUNNING", juce::String::fromUTF8("실행 중인 준비나 파일 작업이 끝난 뒤 계획을 적용해 주세요."));
  if (engine->hostFailed()) return failure(409, "PLUGIN_HOST_FAILED", juce::String::fromUTF8("플러그인 호스트를 복구한 뒤 계획을 적용해 주세요."));
  const auto plan = command["operation"]["plan"];
  if (plan["projectId"].toString() != projectId)
    return failure(409, "PROJECT_CONFLICT", juce::String::fromUTF8("다른 프로젝트에서 만든 계획입니다. 현재 프로젝트로 다시 요청해 주세요."));
  if (static_cast<juce::int64>(command["expectedRevision"]) != revision || static_cast<juce::int64>(plan["expectedRevision"]) != revision)
    return failure(409, "REVISION_CONFLICT", juce::String::fromUTF8("계획을 만든 뒤 프로젝트가 바뀌었습니다. 현재 상태로 다시 요청해 주세요."));
  auto work = std::make_shared<AiPlanWork>();
  work->command = command.clone(); work->body = body; work->source = source;
  work->sourceProjectId = projectId; work->sourceRevision = revision;
  auto error = prepareAiOperations(plan, engine->snapshot(), work->operations);
  if (error.isNotEmpty()) return failure(409, "AI_TARGET_REJECTED", error);
  const IntentExecutionContext context{source, false, static_cast<int>(work->operations.size()), false};
  for (const auto &operation : work->operations) {
    const auto allowed = engine->checkIntentOperation(operation, context);
    if (allowed != IntentGuardResult::Allowed)
      return failure(409, allowed == IntentGuardResult::Locked ? "LOCKED" : "AI_TARGET_REJECTED", intentGuardMessage(allowed));
  }
  work->previous = engine->persistentState();
  if (engine->hostFailed()) return failure(409, "PLUGIN_HOST_FAILED", juce::String::fromUTF8("플러그인 상태를 확인하지 못해 계획을 중단했습니다."));
  work->sampleTarget = work->previous.clone();
  auto sequenceTarget = work->previous.clone();
  SequenceDocument nextSequence;
  if (!parseSequence(work->previous["sequence"], nextSequence))
    return failure(409, "AI_TARGET_REJECTED", juce::String::fromUTF8("현재 패턴을 확인하지 못했습니다."));
  for (const auto &operation : work->operations) {
    const auto type = operation["type"].toString();
    if (type == "sample.setEdits") {
      work->sampleTarget.getDynamicObject()->setProperty("sampleEdits", operation["edits"].clone());
      work->sampleChanged = engine->needsSamplePreparation(work->sampleTarget);
    }
    if (type.startsWith("sequence.")) {
      const auto edited = ayotbi::editSequence(operation, nextSequence);
      if (edited.failed()) return failure(409, "AI_TARGET_REJECTED", edited.getErrorMessage());
      work->sequenceChanged = true;
    }
  }
  sequenceTarget.getDynamicObject()->setProperty("sequence", serializeSequence(nextSequence));
  const auto cache = engine->sequenceCacheSnapshot();
  const auto resolver = sequenceResolver();
  const auto pending = object({{"commandId", id}, {"status", "pending"}, {"revision", revision}});
  results[id] = pending; commandBodies[id] = body;
  if (!persist()) {
    results.erase(id); commandBodies.erase(id);
    return failure(507, "SAVE_FAILED", juce::String::fromUTF8("계획 복구 기록을 저장하지 못해 편집을 시작하지 않았습니다."));
  }
  pendingSampleEditId = id;
  engine->closeEditor();
  for (int track = 0; track < mixerTrackCount; ++track) engine->closeTrackEditor(track);
  std::thread([work, sequenceTarget, cache, resolver, active = alive, state = this]() mutable {
    try {
      if (work->sampleChanged) {
        work->nextSample = AudioEngine::prepareSampleState(work->sampleTarget);
        work->error = work->nextSample.error;
        if (work->error.isEmpty()) {
          work->previousSample = AudioEngine::prepareSampleState(work->previous);
          work->error = work->previousSample.error;
        }
      }
      if (work->error.isEmpty() && work->sequenceChanged) {
        work->previousSequence = AudioEngine::prepareSequenceState(work->previous, resolver, work->error, cache);
        if (work->error.isEmpty()) work->nextSequence = AudioEngine::prepareSequenceState(sequenceTarget, resolver, work->error, cache);
      }
    } catch (const std::exception &) { work->error = juce::String::fromUTF8("계획을 준비할 처리 자원이나 메모리가 부족합니다."); }
    juce::MessageManager::callAsync([active, state, work] { if (active->load()) state->finishTrustedPlan(work); });
  }).detach();
  return {202, pending};
}

void BridgeSession::finishTrustedPlan(std::shared_ptr<AiPlanWork> work) {
  const auto id = work->command["commandId"].toString();
  if (pendingSampleEditId != id) return;
  auto error = work->error;
  juce::String code = "AI_PLAN_FAILED";
  if (engine->hostFailed()) {
    error = juce::String::fromUTF8("플러그인 호스트가 중단돼 준비한 계획을 적용하지 않았습니다.");
    code = "PLUGIN_HOST_FAILED";
  }
  if (!storageWritable) {
    error = juce::String::fromUTF8("저장 실패로 계획을 적용하지 않았습니다. 마지막 저장 파일을 보존했습니다.");
    code = "RECOVERY_REQUIRED";
  }
  if (projectId != work->sourceProjectId || revision != work->sourceRevision) {
    error = juce::String::fromUTF8("계획 준비 중 프로젝트가 바뀌어 적용하지 않았습니다.");
    code = "REVISION_CONFLICT";
  }
  std::vector<juce::var> verified;
  if (error.isEmpty()) error = prepareAiOperations(work->command["operation"]["plan"], engine->snapshot(), verified);
  const IntentExecutionContext context{work->source, false, static_cast<int>(work->operations.size()), false};
  if (error.isEmpty()) for (const auto &operation : work->operations) {
    const auto allowed = engine->checkIntentOperation(operation, context);
    if (allowed != IntentGuardResult::Allowed) { error = intentGuardMessage(allowed); code = allowed == IntentGuardResult::Locked ? "LOCKED" : "AI_TARGET_REJECTED"; break; }
  }
  const auto previousHistory = history;
  const auto previousRevision = revision;
  auto rollback = juce::String("restored");
  bool mutated = false;
  {
    AudioEngine::ScopedBatchEdit transaction(*engine);
    try {
      if (error.isEmpty()) {
        mutated = true;
        if (work->sampleChanged) error = engine->restorePreparedState(work->sampleTarget, std::move(work->nextSample));
        for (const auto &operation : work->operations) {
          if (error.isNotEmpty()) break;
          const auto type = operation["type"].toString();
          if (type == "output.setGain") engine->setGain(static_cast<float>(operation["value"]));
          else if (type == "plugin.setBypass") engine->setBypassed(static_cast<bool>(operation["bypassed"]));
          else if (type == "plugin.setParameter") {
            if (!engine->setParameter(static_cast<int>(operation["index"]), static_cast<float>(operation["value"])))
              error = juce::String::fromUTF8("플러그인 파라미터 적용에 실패했습니다.");
          } else if (type.startsWith("mixer.") || type.startsWith("track.")) error = engine->editMixer(operation);
        }
        if (error.isEmpty() && work->sequenceChanged) engine->applyPreparedSequence(std::move(work->nextSequence));
        engine->consumePluginChange();
        if (error.isEmpty()) {
          const auto changed = juce::JSON::toString(work->previous, true) != juce::JSON::toString(engine->persistentState(), true);
          if (changed) { history.record(work->previous); ++revision; }
          results[id] = object({{"commandId", id}, {"status", "applied"}, {"revision", revision}});
          if (!persist()) { error = juce::String::fromUTF8("계획 결과 저장에 실패해 이전 편집으로 돌렸습니다."); code = "SAVE_FAILED"; }
        }
      }
    } catch (const std::exception &) { error = juce::String::fromUTF8("계획 적용에 실패해 이전 편집으로 돌렸습니다."); }
    if (error.isNotEmpty() && mutated) {
      try {
        if (work->sequenceChanged && work->previousSequence) engine->applyPreparedSequence(std::move(work->previousSequence));
        const auto restored = work->sampleChanged ? engine->restorePreparedState(work->previous, std::move(work->previousSample)) : engine->restore(work->previous);
        if (restored.isNotEmpty()) { rollback = "unverified"; error += " " + restored; }
      } catch (const std::exception &) { rollback = "unverified"; }
      history = previousHistory; revision = previousRevision;
      engine->consumePluginChange();
    }
  }
  pendingSampleEditId.clear();
  if (error.isNotEmpty()) {
    results[id] = object({{"commandId", id}, {"status", "failed"}, {"revision", revision}, {"code", code}, {"message", error}, {"rollback", rollback}});
    lastError = error;
    if (rollback == "unverified") { storageWritable = false; engine->setPlaying(false); }
    else if (!persist()) {
      storageWritable = false; engine->setPlaying(false);
      lastError = juce::String::fromUTF8("이전 편집은 복원했지만 저장 기록을 확인하지 못해 추가 편집을 멈췄습니다.");
      results[id].getDynamicObject()->setProperty("rollback", "unverified");
    }
  } else lastError.clear();
}
} // namespace ayotbi
