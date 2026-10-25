#include "intent-lock-guard.h"
#include <cassert>
#include <iostream>

using namespace ayotbi;

int main() {
  const IntentTopology topology{{{"clip-a", 1}, {"clip-b", 2}}};
  const IntentExecutionContext direct{IntentEditSource::Direct, true, 1};
  const std::vector<IntentTarget> kick{{IntentTargetKind::Pad, "pad-0"}};
  IntentEffect effect;
  effect.kind = IntentEffectKind::Pad;
  effect.pad = 0;
  for (const auto source : {IntentEditSource::Direct, IntentEditSource::Ai, IntentEditSource::Candidate}) {
    assert(checkIntentLocks(kick, topology, effect, {source, true, 1}) == IntentGuardResult::Locked);
  }
  effect.pad = 1;
  assert(checkIntentLocks(kick, topology, effect, direct) == IntentGuardResult::Allowed);
  effect.kind = IntentEffectKind::Track;
  effect.track = 0;
  assert(checkIntentLocks(kick, topology, effect, direct) == IntentGuardResult::Locked);
  effect.track = 1;
  assert(checkIntentLocks(kick, topology, effect, direct) == IntentGuardResult::Allowed);
  effect.kind = IntentEffectKind::Global;
  assert(checkIntentLocks(kick, topology, effect, direct) == IntentGuardResult::Locked);
  const std::vector<IntentTarget> clipLock{{IntentTargetKind::Clip, "clip-a"}};
  effect.kind = IntentEffectKind::Track;
  effect.track = 1;
  assert(checkIntentLocks(clipLock, topology, effect, direct) == IntentGuardResult::Locked);
  effect.track = 2;
  assert(checkIntentLocks(clipLock, topology, effect, direct) == IntentGuardResult::Allowed);
  effect.kind = IntentEffectKind::Clip;
  effect.clipId = "clip-a";
  assert(checkIntentLocks(clipLock, topology, effect, direct) == IntentGuardResult::Locked);
  const std::vector<IntentTarget> trackLock{{IntentTargetKind::Track, "audio-2"}};
  effect.kind = IntentEffectKind::ClipPlacement;
  effect.clipId = "clip-a";
  effect.track = 2;
  assert(checkIntentLocks(trackLock, topology, effect, direct) == IntentGuardResult::Locked);
  effect.track = 3;
  assert(checkIntentLocks(trackLock, topology, effect, direct) == IntentGuardResult::Allowed);
  effect.kind = IntentEffectKind::LockChange;
  effect.target = {IntentTargetKind::Pad, "pad-0"};
  assert(checkIntentLocks(kick, topology, effect, direct) == IntentGuardResult::Allowed);
  assert(checkIntentLocks(kick, topology, effect, {IntentEditSource::Ai, true, 1}) == IntentGuardResult::ExplicitActionRequired);
  assert(checkIntentLocks(kick, topology, effect, {IntentEditSource::Candidate, true, 1}) == IntentGuardResult::ExplicitActionRequired);
  assert(checkIntentLocks(kick, topology, effect, {IntentEditSource::Direct, true, 2}) == IntentGuardResult::ExplicitActionRequired);
  assert(checkIntentLocks(kick, topology, effect, {IntentEditSource::Direct, false, 1}) == IntentGuardResult::ExplicitActionRequired);
  effect.kind = IntentEffectKind::History;
  assert(checkIntentLocks(kick, topology, effect, direct) == IntentGuardResult::Allowed);
  assert(checkIntentLocks(kick, topology, effect, {IntentEditSource::Ai, true, 1}) == IntentGuardResult::ExplicitActionRequired);
  effect.kind = IntentEffectKind::ProjectReplace;
  assert(checkIntentLocks(kick, topology, effect, direct) == IntentGuardResult::Locked);
  assert(checkIntentLocks(kick, topology, effect, {IntentEditSource::Direct, true, 1, true}) == IntentGuardResult::Allowed);
  assert(checkIntentLocks(kick, topology, effect, {IntentEditSource::Ai, true, 1, true}) == IntentGuardResult::ExplicitActionRequired);
  effect.kind = IntentEffectKind::Unknown;
  assert(checkIntentLocks({}, topology, effect, direct) == IntentGuardResult::UnknownEffect);
  assert(!validateIntentLocks(topology, {{IntentTargetKind::Clip, "missing"}}));
  assert(!validateIntentLocks(topology, {{IntentTargetKind::Pad, "pad-0"}, {IntentTargetKind::Pad, "pad-0"}}));
  assert(checkIntentPluginChanges(kick, topology, 1U) == IntentGuardResult::Locked);
  assert(checkIntentPluginChanges(kick, topology, 1U << 1) == IntentGuardResult::Allowed);
  assert(checkIntentPluginChanges(kick, topology, 1U << 8) == IntentGuardResult::Locked);
  assert(checkIntentPluginChanges(kick, topology, (1U << 1) | (1U << 3)) == IntentGuardResult::Allowed);
  assert(checkIntentPluginChanges(kick, topology, 0) == IntentGuardResult::Locked);
  assert(checkIntentPluginChanges(kick, topology, 1U << 9) == IntentGuardResult::UnknownEffect);
  std::cout << "intent-locks: direct/AI/candidate guards, parent/child, global, clip destination, explicit unlock/history, preserved project switch passed\n";
}
