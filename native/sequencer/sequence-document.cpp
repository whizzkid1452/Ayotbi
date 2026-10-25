#include "sequence-document.h"
#include "../sample-dsp/sample-edit-state.h"
#include <algorithm>
#include <cmath>
#include <set>

namespace ayotbi {
namespace {
juce::var object(std::initializer_list<std::pair<juce::String, juce::var>> fields) {
  auto *value = new juce::DynamicObject();
  for (const auto &[key, field] : fields)
    value->setProperty(key, field);
  return value;
}
bool keys(const juce::var &value, std::initializer_list<juce::String> expected) {
  const auto *data = value.getDynamicObject();
  if (!data || data->getProperties().size() != static_cast<int>(expected.size()))
    return false;
  for (const auto &key : expected)
    if (!data->hasProperty(key))
      return false;
  return true;
}
bool keysWithEdits(const juce::var &value, std::initializer_list<juce::String> required) {
  auto copy = value.clone();
  if (auto *object = copy.getDynamicObject()) object->removeProperty("edits");
  if (!keys(copy, required)) return false;
  SampleEdits edits;
  return !value.hasProperty("edits") || value["edits"].isVoid() || value["edits"].isUndefined() || readSampleEdits(value["edits"], edits);
}
std::optional<SampleEdits> decodeEdits(const juce::var &value) {
  SampleEdits edits;
  return readSampleEdits(value["edits"], edits) ? std::optional<SampleEdits>(edits) : std::nullopt;
}
bool number(const juce::var &value, double minimum, double maximum, bool integer = false) {
  if (!value.isInt() && !value.isInt64() && !value.isDouble())
    return false;
  const auto decoded = static_cast<double>(value);
  return std::isfinite(decoded) && decoded >= minimum && decoded <= maximum &&
         (!integer || std::floor(decoded) == decoded);
}
bool assetId(const juce::var &value) {
  return value.isString() && value.toString().length() == 64 &&
         value.toString().containsOnly("0123456789abcdef");
}
bool clipId(const juce::var &value) {
  return value.isString() && value.toString().isNotEmpty() && value.toString().length() <= 128 &&
         value.toString().containsOnly("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_");
}
bool validClip(const juce::var &value) {
  return clipId(value["clipId"]) && assetId(value["assetId"]) &&
         number(value["trackIndex"], 1, 7, true) &&
         number(value["startTick"], 0, sequenceLengthTicks - 1, true) &&
         number(value["lengthTicks"], 1, sequenceLengthTicks, true) &&
         static_cast<int>(value["startTick"]) + static_cast<int>(value["lengthTicks"]) <= sequenceLengthTicks;
}
SequenceClip decodeClip(const juce::var &value) {
  return {value["clipId"].toString().toStdString(), value["assetId"].toString().toStdString(),
          static_cast<int>(value["trackIndex"]), static_cast<int>(value["startTick"]),
          static_cast<int>(value["lengthTicks"]), decodeEdits(value)};
}
} // namespace

juce::var serializeSequence(const SequenceDocument &document) {
  juce::Array<juce::var> pads, clips;
  for (const auto &pad : document.pads) {
    juce::Array<juce::var> steps;
    for (const auto velocity : pad.steps)
      steps.add(velocity);
    pads.add(object({{"assetId", juce::String(pad.assetId)}, {"steps", steps}, {"edits", pad.edits ? sampleEditsState(*pad.edits) : juce::var()}}));
  }
  for (const auto &clip : document.clips)
    clips.add(object({{"clipId", juce::String(clip.id)}, {"assetId", juce::String(clip.assetId)},
                      {"trackIndex", clip.track}, {"startTick", clip.startTick}, {"lengthTicks", clip.lengthTicks},
                      {"edits", clip.edits ? sampleEditsState(*clip.edits) : juce::var()}}));
  return object({{"enabled", document.enabled}, {"tempoBpm", document.tempoBpm},
                 {"pads", pads}, {"clips", clips}});
}

bool parseSequence(const juce::var &value, SequenceDocument &document) {
  if (!keys(value, {"enabled", "tempoBpm", "pads", "clips"}) || !value["enabled"].isBool() ||
      !number(value["tempoBpm"], 20, 300) || !value["pads"].isArray() ||
      value["pads"].size() != sequencePadCount || !value["clips"].isArray() ||
      value["clips"].size() > sequenceMaximumClips)
    return false;
  SequenceDocument next;
  next.enabled = static_cast<bool>(value["enabled"]);
  next.tempoBpm = static_cast<double>(value["tempoBpm"]);
  for (int index = 0; index < sequencePadCount; ++index) {
    const auto pad = value["pads"][index];
    if (!keysWithEdits(pad, {"assetId", "steps"}) || !pad["assetId"].isString() ||
        (pad["assetId"].toString().isNotEmpty() && !assetId(pad["assetId"])) ||
        !pad["steps"].isArray() || pad["steps"].size() != sequenceStepCount)
      return false;
    next.pads[index].assetId = pad["assetId"].toString().toStdString();
    next.pads[index].edits = decodeEdits(pad);
    if (next.pads[index].assetId.empty() && next.pads[index].edits) return false;
    for (int step = 0; step < sequenceStepCount; ++step) {
      if (!number(pad["steps"][step], 0, 1))
        return false;
      next.pads[index].steps[step] = static_cast<float>(pad["steps"][step]);
      if (next.pads[index].assetId.empty() && next.pads[index].steps[step] != 0)
        return false;
    }
  }
  std::set<std::string> ids;
  for (const auto &clip : *value["clips"].getArray()) {
    if (!keysWithEdits(clip, {"clipId", "assetId", "trackIndex", "startTick", "lengthTicks"}) || !validClip(clip) ||
        !ids.insert(clip["clipId"].toString().toStdString()).second)
      return false;
    next.clips.push_back(decodeClip(clip));
  }
  document = std::move(next);
  return true;
}

bool validSequenceOperation(const juce::var &operation) {
  const auto type = operation["type"].toString();
  if (type == "sequence.setEnabled")
    return keys(operation, {"type", "enabled"}) && operation["enabled"].isBool();
  if (type == "sequence.setTempo")
    return keys(operation, {"type", "tempoBpm"}) && number(operation["tempoBpm"], 20, 300);
  if (type == "sequence.assignPad")
    return keysWithEdits(operation, {"type", "padIndex", "assetId"}) && number(operation["padIndex"], 0, 15, true) && assetId(operation["assetId"]);
  if (type == "sequence.clearPad")
    return keys(operation, {"type", "padIndex"}) && number(operation["padIndex"], 0, 15, true);
  if (type == "sequence.setStep")
    return keys(operation, {"type", "padIndex", "step", "velocity"}) &&
           number(operation["padIndex"], 0, 15, true) && number(operation["step"], 0, 127, true) && number(operation["velocity"], 0, 1);
  if (type == "sequence.placeClip")
    return keysWithEdits(operation, {"type", "clipId", "assetId", "trackIndex", "startTick", "lengthTicks"}) && validClip(operation);
  if (type == "sequence.removeClip")
    return keys(operation, {"type", "clipId"}) && clipId(operation["clipId"]);
  return false;
}

juce::Result editSequence(const juce::var &operation, SequenceDocument &document) {
  if (!validSequenceOperation(operation))
    return juce::Result::fail(juce::String::fromUTF8("지원하는 패턴 편집 형식이 필요합니다."));
  const auto type = operation["type"].toString();
  const auto pad = static_cast<int>(operation["padIndex"]);
  if (type == "sequence.setEnabled")
    document.enabled = static_cast<bool>(operation["enabled"]);
  else if (type == "sequence.setTempo")
    document.tempoBpm = static_cast<double>(operation["tempoBpm"]);
  else if (type == "sequence.assignPad") {
    document.pads[pad].assetId = operation["assetId"].toString().toStdString();
    document.pads[pad].edits = decodeEdits(operation);
  }
  else if (type == "sequence.clearPad")
    document.pads[pad] = {};
  else if (type == "sequence.setStep") {
    if (document.pads[pad].assetId.empty())
      return juce::Result::fail(juce::String::fromUTF8("패드에 원본을 먼저 할당해 주세요."));
    document.pads[pad].steps[static_cast<int>(operation["step"])] = static_cast<float>(operation["velocity"]);
  } else {
    const auto id = operation["clipId"].toString().toStdString();
    const auto found = std::find_if(document.clips.begin(), document.clips.end(), [&](const auto &clip) { return clip.id == id; });
    if (type == "sequence.removeClip") {
      if (found == document.clips.end())
        return juce::Result::fail(juce::String::fromUTF8("삭제할 클립을 찾지 못했습니다."));
      document.clips.erase(found);
    } else if (found != document.clips.end()) {
      auto next = decodeClip(operation);
      if (!operation.hasProperty("edits") && next.assetId == found->assetId) next.edits = found->edits;
      *found = std::move(next);
    }
    else if (document.clips.size() >= sequenceMaximumClips)
      return juce::Result::fail(juce::String::fromUTF8("클립은 128개까지 배치할 수 있습니다."));
    else
      document.clips.push_back(decodeClip(operation));
  }
  return juce::Result::ok();
}
} // namespace ayotbi
