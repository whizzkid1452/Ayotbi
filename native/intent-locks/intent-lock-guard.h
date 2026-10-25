#pragma once
#include <string>
#include <cstdint>
#include <vector>

namespace ayotbi {
enum class IntentTargetKind { Track, Pad, Clip };
struct IntentTarget {
  IntentTargetKind kind = IntentTargetKind::Track;
  std::string id;
  bool operator==(const IntentTarget &) const = default;
};
struct IntentClipLocation {
  std::string id;
  int track = 1;
};
struct IntentTopology {
  std::vector<IntentClipLocation> clips;
};
enum class IntentEffectKind { None, Global, Track, Pad, Clip, ClipPlacement, LockChange, History, ProjectReplace, Unknown };
struct IntentEffect {
  IntentEffectKind kind = IntentEffectKind::Unknown;
  int track = -1, pad = -1;
  std::string clipId;
  IntentTarget target;
};
enum class IntentEditSource { Direct, Ai, Candidate };
struct IntentExecutionContext {
  // 입력 JSON의 source 표시가 아니라 인증한 실행 경로에서 구성한다.
  IntentEditSource source = IntentEditSource::Direct;
  bool explicitUserAction = false;
  int operationCount = 1;
  bool preservesPreviousProject = false;
};
enum class IntentGuardResult { Allowed, Locked, TargetNotFound, ExplicitActionRequired, UnknownEffect };

std::string intentTrackId(int track);
bool intentTargetExists(const IntentTopology &topology, const IntentTarget &target);
bool validateIntentLocks(const IntentTopology &topology, const std::vector<IntentTarget> &locks);
IntentGuardResult checkIntentLocks(const std::vector<IntentTarget> &locks, const IntentTopology &topology,
                                   const IntentEffect &effect, const IntentExecutionContext &context);
IntentGuardResult checkIntentPluginChanges(const std::vector<IntentTarget> &locks, const IntentTopology &topology,
                                            std::uint32_t changedTrackMask);
} // namespace ayotbi
