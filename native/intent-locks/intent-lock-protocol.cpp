#include "intent-lock-protocol.h"
#include "../sequencer/sequence-document.h"

namespace ayotbi {
namespace {
bool keys(const juce::var &value, std::initializer_list<juce::String> expected) {
  const auto *data = value.getDynamicObject();
  if (!data || data->getProperties().size() != static_cast<int>(expected.size())) return false;
  for (const auto &key : expected)
    if (!data->hasProperty(key)) return false;
  return true;
}
bool validTarget(const juce::var &value) {
  const auto basic = keys(value, {"type", "id"}) && value["type"].isString() && value["id"].isString() &&
         (value["type"].toString() == "track" || value["type"].toString() == "pad" || value["type"].toString() == "clip") &&
         value["id"].toString().isNotEmpty() && value["id"].toString().length() <= 128 &&
         value["id"].toString().containsOnly("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_");
  if (!basic) return false;
  return value["type"].toString() == "clip" || intentTargetExists({}, intentTargetFromVar(value));
}
} // namespace

IntentTopology intentTopology(const SequenceDocument &sequence) {
  IntentTopology topology;
  for (const auto &clip : sequence.clips) topology.clips.push_back({clip.id, clip.track});
  return topology;
}

IntentTarget intentTargetFromVar(const juce::var &value) {
  const auto type = value["type"].toString();
  return {type == "track" ? IntentTargetKind::Track : type == "pad" ? IntentTargetKind::Pad : IntentTargetKind::Clip,
          value["id"].toString().toStdString()};
}

juce::var serializeIntentLocks(const std::vector<IntentTarget> &locks) {
  juce::Array<juce::var> values;
  for (const auto &target : locks) {
    auto *value = new juce::DynamicObject();
    value->setProperty("type", target.kind == IntentTargetKind::Track ? "track" : target.kind == IntentTargetKind::Pad ? "pad" : "clip");
    value->setProperty("id", juce::String(target.id));
    values.add(juce::var(value));
  }
  return values;
}

bool parseIntentLocks(const juce::var &value, const IntentTopology &topology, std::vector<IntentTarget> &locks) {
  if (!value.isArray() || value.size() > 152) return false;
  std::vector<IntentTarget> next;
  for (const auto &entry : *value.getArray()) {
    if (!validTarget(entry)) return false;
    next.push_back(intentTargetFromVar(entry));
  }
  if (!validateIntentLocks(topology, next)) return false;
  locks = std::move(next);
  return true;
}

bool validIntentLockOperation(const juce::var &operation) {
  return keys(operation, {"type", "target", "locked"}) && operation["type"].toString() == "lock.set" &&
         validTarget(operation["target"]) && operation["locked"].isBool();
}

IntentEffect classifyIntentEffect(const juce::var &operation, const juce::var &mixerSnapshot) {
  const auto type = operation["type"].toString();
  IntentEffect effect;
  if (type == "lock.set") {
    effect.kind = IntentEffectKind::LockChange;
    effect.target = intentTargetFromVar(operation["target"]);
  } else if (type == "project.undo" || type == "project.redo")
    effect.kind = IntentEffectKind::History;
  else if (type == "project.openPackage" || type == "project.importDocument" || type == "project.restore" || type == "project.new")
    effect.kind = IntentEffectKind::ProjectReplace;
  else if (type == "sequence.setTempo" || type == "sequence.setEnabled" || type == "output.setGain" ||
           type == "plugin.choose" || type == "plugin.openEditor" || type == "plugin.setParameter" ||
           type == "plugin.setBypass" || type == "plugin.remove")
    effect.kind = IntentEffectKind::Global;
  else if (type == "sequence.assignPad" || type == "sequence.clearPad" || type == "sequence.setStep") {
    effect.kind = IntentEffectKind::Pad;
    effect.pad = static_cast<int>(operation["padIndex"]);
  } else if (type == "sequence.placeClip") {
    effect.kind = IntentEffectKind::ClipPlacement;
    effect.clipId = operation["clipId"].toString().toStdString();
    effect.track = static_cast<int>(operation["trackIndex"]);
  } else if (type == "sequence.removeClip") {
    effect.kind = IntentEffectKind::Clip;
    effect.clipId = operation["clipId"].toString().toStdString();
  } else if (type == "mixer.setTrack") {
    effect.track = static_cast<int>(operation["trackIndex"]);
    const auto before = mixerSnapshot["tracks"][effect.track]["solo"];
    effect.kind = !before.isBool() || static_cast<bool>(before) != static_cast<bool>(operation["solo"])
                      ? IntentEffectKind::Global : IntentEffectKind::Track;
  } else if (type == "track.choosePlugin" || type == "track.openPluginEditor" || type == "track.setPluginParameter" ||
             type == "track.setPluginBypass" || type == "track.removePlugin") {
    effect.kind = IntentEffectKind::Track;
    effect.track = static_cast<int>(operation["trackIndex"]);
  } else if (type == "transport.play" || type == "transport.stop" || type == "sample.choose" || type == "sample.useAsset" ||
             type == "sample.setEdits" || type == "project.savePackage" ||
             type == "project.exportWav" || type == "project.exportDocument" || type == "asset.setMetadata") {
    // 원본은 불변이며 미리듣기 편집은 패드·클립의 원본 참조를 변경하지 않는다.
    effect.kind = IntentEffectKind::None;
  }
  return effect;
}

IntentGuardResult checkIntentCheckpoint(const juce::var &current, const juce::var &target) {
  SequenceDocument before, after;
  if ((current.hasProperty("sequence") && !parseSequence(current["sequence"], before)) ||
      (target.hasProperty("sequence") && !parseSequence(target["sequence"], after)))
    return IntentGuardResult::UnknownEffect;
  std::vector<IntentTarget> locks;
  if (!parseIntentLocks(current["locks"], intentTopology(before), locks)) return IntentGuardResult::UnknownEffect;
  if (locks.empty()) return IntentGuardResult::Allowed;
  const auto equal = [](const juce::var &left, const juce::var &right) {
    return juce::JSON::toString(left, true) == juce::JSON::toString(right, true);
  };
  for (const auto &key : {"outputGain", "bypassed", "pluginPath", "pluginState"})
    if (!equal(current[key], target[key])) return IntentGuardResult::Locked;
  if (before.enabled != after.enabled || before.tempoBpm != after.tempoBpm) return IntentGuardResult::Locked;
  for (int track = 0; track < 8; ++track)
    if (!equal(current["mixer"]["tracks"][track]["solo"], target["mixer"]["tracks"][track]["solo"]))
      return IntentGuardResult::Locked;
  const auto trackEqual = [&](int track) { return equal(current["mixer"]["tracks"][track], target["mixer"]["tracks"][track]); };
  const auto clip = [](const juce::var &state, const std::string &id) {
    if (const auto *clips = state["sequence"]["clips"].getArray())
      for (const auto &value : *clips) if (value["clipId"].toString().toStdString() == id) return value;
    return juce::var();
  };
  const auto trackClips = [](const juce::var &state, int track) {
    juce::Array<juce::var> values;
    if (const auto *clips = state["sequence"]["clips"].getArray())
      for (const auto &value : *clips) if (static_cast<int>(value["trackIndex"]) == track) values.add(value);
    return juce::var(values);
  };
  for (const auto &lock : locks) {
    if (lock.kind == IntentTargetKind::Track) {
      const auto track = lock.id == "sampler" ? 0 : juce::String(lock.id).fromLastOccurrenceOf("-", false, false).getIntValue();
      if (!trackEqual(track)) return IntentGuardResult::Locked;
      if (track == 0 ? !equal(current["sequence"]["pads"], target["sequence"]["pads"])
                     : !equal(trackClips(current, track), trackClips(target, track))) return IntentGuardResult::Locked;
    } else if (lock.kind == IntentTargetKind::Pad) {
      const auto pad = juce::String(lock.id).fromLastOccurrenceOf("-", false, false).getIntValue();
      if (!trackEqual(0) || !equal(current["sequence"]["pads"][pad], target["sequence"]["pads"][pad])) return IntentGuardResult::Locked;
    } else {
      const auto original = clip(current, lock.id), restored = clip(target, lock.id);
      if (original.isVoid() || !equal(original, restored) || !trackEqual(static_cast<int>(original["trackIndex"])))
        return IntentGuardResult::Locked;
    }
  }
  return IntentGuardResult::Allowed;
}

juce::String intentGuardMessage(IntentGuardResult result) {
  if (result == IntentGuardResult::Locked)
    return juce::String::fromUTF8("고정한 소리에 영향을 주는 편집입니다. 해당 패드·클립·트랙의 고정을 직접 해제한 뒤 다시 편집해 주세요.");
  if (result == IntentGuardResult::ExplicitActionRequired)
    return juce::String::fromUTF8("고정 변경·이력 복원·프로젝트 전환은 사용자가 직접 누른 단독 요청만 가능합니다.");
  if (result == IntentGuardResult::TargetNotFound)
    return juce::String::fromUTF8("고정하거나 편집할 대상을 찾지 못했습니다.");
  return juce::String::fromUTF8("영향 범위가 확인되지 않은 편집은 실행할 수 없습니다.");
}
} // namespace ayotbi
