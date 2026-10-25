#pragma once
#include <juce_core/juce_core.h>
#include <deque>
#include <cmath>

namespace ayotbi {
// 엔진의 체크포인트만 보관한다. 리비전과 완료 명령 기록은 되돌리지 않는다.
class ProjectHistory final {
public:
  static constexpr size_t maximumEntries = 128;
  static constexpr size_t maximumBytes = 32 * 1024 * 1024;

  bool canUndo() const { return !past.empty(); }
  bool canRedo() const { return !future.empty(); }
  const juce::var &undoTarget() const { return past.back(); }
  const juce::var &redoTarget() const { return future.back(); }

  void record(const juce::var &previous) {
    future.clear();
    past.push_back(previous.clone());
    trim();
  }
  void didUndo(const juce::var &current) {
    future.push_back(current.clone());
    past.pop_back();
    trim();
  }
  void didRedo(const juce::var &current) {
    past.push_back(current.clone());
    future.pop_back();
    trim();
  }

  juce::var serialize() const {
    auto *value = new juce::DynamicObject();
    value->setProperty("version", 1);
    juce::Array<juce::var> undo, redo;
    for (const auto &entry : past) undo.add(entry);
    for (const auto &entry : future) redo.add(entry);
    value->setProperty("undo", undo);
    value->setProperty("redo", redo);
    return juce::var(value);
  }

  bool restore(const juce::var &value) {
    const auto *data = value.getDynamicObject();
    if (!data || data->getProperties().size() != 3 || !value["version"].isInt() ||
        static_cast<int>(value["version"]) != 1 || !value["undo"].isArray() ||
        !value["redo"].isArray()) return false;
    const auto &undo = *value["undo"].getArray();
    const auto &redo = *value["redo"].getArray();
    if (static_cast<size_t>(undo.size() + redo.size()) > maximumEntries ||
        juce::JSON::toString(value, true).getNumBytesAsUTF8() > maximumBytes) return false;
    for (const auto &entries : {undo, redo})
      for (const auto &entry : entries)
        if (!validCheckpoint(entry)) return false;
    past.assign(undo.begin(), undo.end());
    future.assign(redo.begin(), redo.end());
    return true;
  }

private:
  static bool validCheckpoint(const juce::var &entry) {
    const auto gain = entry["outputGain"];
    return entry.isObject() && entry["samplePath"].isString() &&
           entry["pluginPath"].isString() && entry["pluginState"].isString() &&
           entry["bypassed"].isBool() && (gain.isDouble() || gain.isInt() || gain.isInt64()) &&
           std::isfinite(static_cast<double>(gain)) && static_cast<double>(gain) >= 0 &&
           static_cast<double>(gain) <= 1;
  }
  void trim() {
    // 오래된 체크포인트부터 제거해 최근 Undo/Redo 연결을 유지한다.
    while (past.size() + future.size() > maximumEntries ||
           juce::JSON::toString(serialize(), true).getNumBytesAsUTF8() > maximumBytes) {
      if (!past.empty()) past.pop_front();
      else if (!future.empty()) future.pop_front();
      else break;
    }
  }
  std::deque<juce::var> past, future;
};
} // namespace ayotbi
