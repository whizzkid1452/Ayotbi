#include "intent-lock-guard.h"
#include <algorithm>

namespace ayotbi {
std::string intentTrackId(int track) {
  return track == 0 ? "sampler" : "audio-" + std::to_string(track);
}

bool intentTargetExists(const IntentTopology &topology, const IntentTarget &target) {
  if (target.kind == IntentTargetKind::Track) {
    for (int track = 0; track < 8; ++track)
      if (target.id == intentTrackId(track)) return true;
    return false;
  }
  if (target.kind == IntentTargetKind::Pad) {
    for (int pad = 0; pad < 16; ++pad)
      if (target.id == "pad-" + std::to_string(pad)) return true;
    return false;
  }
  return target.kind == IntentTargetKind::Clip && std::any_of(topology.clips.begin(), topology.clips.end(), [&](const auto &clip) {
    return clip.id == target.id;
  });
}

bool validateIntentLocks(const IntentTopology &topology, const std::vector<IntentTarget> &locks) {
  if (locks.size() > 8 + 16 + 128) return false;
  std::vector<IntentTarget> seen;
  for (const auto &target : locks) {
    if (!intentTargetExists(topology, target) || std::find(seen.begin(), seen.end(), target) != seen.end())
      return false;
    seen.push_back(target);
  }
  return true;
}

IntentGuardResult checkIntentLocks(const std::vector<IntentTarget> &locks, const IntentTopology &topology,
                                   const IntentEffect &effect, const IntentExecutionContext &context) {
  if (!validateIntentLocks(topology, locks)) return IntentGuardResult::UnknownEffect;
  if (effect.kind == IntentEffectKind::Unknown) return IntentGuardResult::UnknownEffect;
  if (effect.kind == IntentEffectKind::LockChange || effect.kind == IntentEffectKind::History) {
    if (context.source != IntentEditSource::Direct || !context.explicitUserAction || context.operationCount != 1)
      return IntentGuardResult::ExplicitActionRequired;
    if (effect.kind == IntentEffectKind::LockChange && !intentTargetExists(topology, effect.target))
      return IntentGuardResult::TargetNotFound;
    // History는 출처만 여기서 검사한다. 실제 대상은 checkIntentCheckpoint로 검사한다.
    return IntentGuardResult::Allowed;
  }
  if (effect.kind == IntentEffectKind::None) return IntentGuardResult::Allowed;
  if (effect.kind == IntentEffectKind::ProjectReplace) {
    if (context.source != IntentEditSource::Direct || !context.explicitUserAction || context.operationCount != 1)
      return IntentGuardResult::ExplicitActionRequired;
    return locks.empty() || context.preservesPreviousProject ? IntentGuardResult::Allowed : IntentGuardResult::Locked;
  }
  if (effect.kind == IntentEffectKind::Global)
    return locks.empty() ? IntentGuardResult::Allowed : IntentGuardResult::Locked;
  if ((effect.kind == IntentEffectKind::Track || effect.kind == IntentEffectKind::ClipPlacement) &&
      (effect.track < 0 || effect.track >= 8)) return IntentGuardResult::TargetNotFound;
  if (effect.kind == IntentEffectKind::Pad && (effect.pad < 0 || effect.pad >= 16))
    return IntentGuardResult::TargetNotFound;
  auto oldTrack = -1;
  for (const auto &clip : topology.clips)
    if (clip.id == effect.clipId) oldTrack = clip.track;
  if (effect.kind == IntentEffectKind::Clip && oldTrack < 0)
    return IntentGuardResult::TargetNotFound;
  auto trackContainsLock = [&](int track, const IntentTarget &lock) {
    if (lock.kind == IntentTargetKind::Track) return lock.id == intentTrackId(track);
    if (lock.kind == IntentTargetKind::Pad) return track == 0;
    return std::any_of(topology.clips.begin(), topology.clips.end(), [&](const auto &clip) {
      return clip.track == track && clip.id == lock.id;
    });
  };
  for (const auto &lock : locks) {
    bool affected = false;
    if (effect.kind == IntentEffectKind::Track)
      affected = trackContainsLock(effect.track, lock);
    else if (effect.kind == IntentEffectKind::Pad)
      affected = (lock.kind == IntentTargetKind::Pad && lock.id == "pad-" + std::to_string(effect.pad)) ||
                 (lock.kind == IntentTargetKind::Track && lock.id == intentTrackId(0));
    else if (effect.kind == IntentEffectKind::Clip || effect.kind == IntentEffectKind::ClipPlacement)
      affected = (lock.kind == IntentTargetKind::Clip && lock.id == effect.clipId) ||
                 (lock.kind == IntentTargetKind::Track &&
                   ((oldTrack >= 0 && lock.id == intentTrackId(oldTrack)) ||
                    (effect.kind == IntentEffectKind::ClipPlacement && lock.id == intentTrackId(effect.track))));
    if (affected) return IntentGuardResult::Locked;
  }
  return IntentGuardResult::Allowed;
}

IntentGuardResult checkIntentPluginChanges(const std::vector<IntentTarget> &locks, const IntentTopology &topology,
                                            std::uint32_t changedTrackMask) {
  if ((changedTrackMask & ~0x1ffU) != 0) return IntentGuardResult::UnknownEffect;
  if (changedTrackMask == 0 || (changedTrackMask & (1U << 8)) != 0) {
    IntentEffect effect;
    effect.kind = IntentEffectKind::Global;
    return checkIntentLocks(locks, topology, effect, {});
  }
  for (int track = 0; track < 8; ++track) {
    if ((changedTrackMask & (1U << track)) == 0) continue;
    IntentEffect effect;
    effect.kind = IntentEffectKind::Track;
    effect.track = track;
    const auto permission = checkIntentLocks(locks, topology, effect, {});
    if (permission != IntentGuardResult::Allowed) return permission;
  }
  return IntentGuardResult::Allowed;
}
} // namespace ayotbi
