#include "ai-plan.h"
#include "../bridge/bridge-session.h"
#include <set>

namespace ayotbi {
namespace {
bool keys(const juce::var &value, std::initializer_list<juce::String> expected) {
  const auto *data = value.getDynamicObject();
  if (!data || data->getProperties().size() != static_cast<int>(expected.size())) return false;
  for (const auto &key : expected) if (!data->hasProperty(key)) return false;
  return true;
}
bool identifier(const juce::var &value, int maximum) {
  return value.isString() && value.toString().isNotEmpty() && value.toString().length() <= maximum &&
         value.toString().containsOnly("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_");
}
bool revision(const juce::var &value) {
  if (!value.isInt() && !value.isInt64() && !value.isDouble()) return false;
  const auto number = static_cast<double>(value);
  return std::isfinite(number) && number >= 0 && number <= 9007199254740991.0 && std::floor(number) == number;
}
bool label(const juce::var &value, int maximum, bool emptyAllowed = false) {
  return value.isString() && (emptyAllowed || value.toString().isNotEmpty()) && value.toString().length() <= maximum;
}
bool identity(const juce::var &value) {
  return keys(value, {"name", "manufacturer", "version"}) && label(value["name"], 120) &&
         label(value["manufacturer"], 120) && label(value["version"], 80, true);
}
juce::var commandOperation(const juce::var &operation) {
  auto result = operation.clone();
  if (auto *data = result.getDynamicObject()) {
    data->removeProperty("plugin");
    data->removeProperty("parameterName");
  }
  return result;
}
bool validOperation(const juce::var &operation) {
  const auto type = operation["type"].toString();
  const auto parameter = type == "plugin.setParameter" || type == "track.setPluginParameter";
  const auto bypass = type == "plugin.setBypass" || type == "track.setPluginBypass";
  if (parameter || bypass) {
    if (!identity(operation["plugin"]) || (parameter && !label(operation["parameterName"], 120))) return false;
    const auto track = type.startsWith("track.");
    if (parameter && !(track ? keys(operation, {"type", "trackIndex", "index", "value", "plugin", "parameterName"})
                             : keys(operation, {"type", "index", "value", "plugin", "parameterName"}))) return false;
    if (bypass && !(track ? keys(operation, {"type", "trackIndex", "bypassed", "plugin"})
                          : keys(operation, {"type", "bypassed", "plugin"}))) return false;
  } else if (type != "output.setGain" && type != "sample.setEdits" && type != "sequence.setTempo" &&
             type != "sequence.setStep" && type != "mixer.setTrack") return false;
  const auto runtime = commandOperation(operation);
  if (type.startsWith("track.") || type == "mixer.setTrack") return validMixerOperation(runtime);
  if (type.startsWith("sequence.")) return validSequenceOperation(runtime);
  if (type == "sample.setEdits") {
    SampleEdits edits;
    return keys(runtime, {"type", "edits"}) && readSampleEdits(runtime["edits"], edits);
  }
  const auto normalized = [](const juce::var &value) {
    return (value.isDouble() || value.isInt() || value.isInt64()) && std::isfinite(static_cast<double>(value)) &&
           static_cast<double>(value) >= 0 && static_cast<double>(value) <= 1;
  };
  if (type == "output.setGain") return keys(runtime, {"type", "value"}) && normalized(runtime["value"]);
  if (type == "plugin.setBypass") return keys(runtime, {"type", "bypassed"}) && runtime["bypassed"].isBool();
  return type == "plugin.setParameter" && keys(runtime, {"type", "index", "value"}) &&
         revision(runtime["index"]) && static_cast<double>(runtime["index"]) <= 65535 && normalized(runtime["value"]);
}
juce::String targetKey(const juce::var &operation) {
  return operation["type"].toString() + ":" + operation["trackIndex"].toString() + ":" +
         operation["index"].toString() + ":" + operation["padIndex"].toString() + ":" + operation["step"].toString();
}
} // namespace

bool validAiPlan(const juce::var &plan) {
  if (!keys(plan, {"format", "schemaVersion", "requestId", "projectId", "expectedRevision", "operations"}) ||
      !plan["format"].isString() || plan["format"].toString() != "ayotbi.ai-plan" ||
      !plan["schemaVersion"].isInt() || static_cast<int>(plan["schemaVersion"]) != 1 ||
      !identifier(plan["requestId"], 64) || !identifier(plan["projectId"], 128) ||
      !revision(plan["expectedRevision"]) || !plan["operations"].isArray() ||
      plan["operations"].size() < 1 || plan["operations"].size() > 128) return false;
  std::set<juce::String> targets;
  for (const auto &operation : *plan["operations"].getArray()) {
    if (!validOperation(operation) || !targets.insert(targetKey(operation)).second) return false;
  }
  return true;
}

juce::String prepareAiOperations(const juce::var &plan, const juce::var &snapshot,
                                  std::vector<juce::var> &operations) {
  if (!validAiPlan(plan)) return juce::String::fromUTF8("지원하는 대상과 값으로 된 편집 계획이 필요합니다.");
  std::vector<juce::var> next;
  for (const auto &operation : *plan["operations"].getArray()) {
    const auto type = operation["type"].toString();
    if (operation.hasProperty("plugin")) {
      const auto plugin = type.startsWith("track.")
          ? snapshot["mixer"]["tracks"][static_cast<int>(operation["trackIndex"])]["plugin"] : snapshot["plugin"];
      if (!plugin.isObject()) return juce::String::fromUTF8("계획에서 요청한 플러그인을 찾지 못했습니다.");
      for (const auto &key : {"name", "manufacturer", "version"})
        if (operation["plugin"][key].toString() != plugin[key].toString())
          return juce::String::fromUTF8("플러그인 제품이나 버전이 달라 계획을 적용하지 않았습니다.");
      if (operation.hasProperty("index")) {
        bool found = false;
        if (const auto *parameters = plugin["parameters"].getArray())
          for (const auto &parameter : *parameters)
            if (static_cast<int>(parameter["index"]) == static_cast<int>(operation["index"]) &&
                parameter["name"].toString() == operation["parameterName"].toString()) found = true;
        if (!found) return juce::String::fromUTF8("실제 노출된 파라미터의 이름과 인덱스를 확인하지 못했습니다.");
      }
    }
    if (type == "sample.setEdits") {
      if (!snapshot["sample"].isObject()) return juce::String::fromUTF8("편집할 샘플이 없습니다.");
      SampleEdits edits;
      if (!readSampleEdits(operation["edits"], edits) ||
          !validateSampleEdits(edits, static_cast<int>(snapshot["sample"]["originalFrames"])).empty())
        return juce::String::fromUTF8("샘플 원본 범위를 벗어난 편집입니다.");
    }
    if (type == "sequence.setStep" && snapshot["sequence"]["pads"][static_cast<int>(operation["padIndex"])]["assetId"].toString().isEmpty())
      return juce::String::fromUTF8("소리가 할당된 패드를 선택해 주세요.");
    if (type == "mixer.setTrack" && !snapshot["mixer"]["tracks"][static_cast<int>(operation["trackIndex"])].isObject())
      return juce::String::fromUTF8("편집할 트랙을 찾지 못했습니다.");
    next.push_back(commandOperation(operation));
  }
  operations = std::move(next);
  return {};
}
} // namespace ayotbi
