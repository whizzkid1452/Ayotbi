#include "intent-lock-protocol.h"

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
  else if (type == "project.openPackage" || type == "project.restore" || type == "project.new")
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
             type == "project.exportWav") {
    // 원본은 불변이며 미리듣기 편집은 패드·클립의 원본 참조를 변경하지 않는다.
    effect.kind = IntentEffectKind::None;
  }
  return effect;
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
