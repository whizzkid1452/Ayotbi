#include "command-ledger.h"
#include "../project-format/project-provenance.h"
#include <cmath>
#include <set>

namespace ayotbi {
namespace {
bool keys(const juce::var &value, std::initializer_list<juce::String> required,
          std::initializer_list<juce::String> optional = {}) {
  const auto *object = value.getDynamicObject();
  if (!object) return false;
  for (const auto &name : required)
    if (!object->hasProperty(name)) return false;
  for (const auto &entry : object->getProperties()) {
    const auto name = entry.name.toString();
    if (std::find(required.begin(), required.end(), name) == required.end() &&
        std::find(optional.begin(), optional.end(), name) == optional.end()) return false;
  }
  return true;
}
bool integer(const juce::var &value, double maximum) {
  if (!value.isInt() && !value.isInt64() && !value.isDouble()) return false;
  const auto number = static_cast<double>(value);
  return std::isfinite(number) && number >= 0 && number <= maximum && std::floor(number) == number;
}
bool identifier(const juce::var &value) {
  return value.isString() && value.toString().isNotEmpty() && value.toString().length() <= 128;
}
bool storedBody(const juce::String &text, const juce::String &id, juce::int64 revision) {
  if (text.getNumBytesAsUTF8() > maximumCommandBodyBytes || !withinJsonDepth(text)) return false;
  const auto value = juce::JSON::parse(text);
  if (!integer(value["protocolVersion"], bridgeProtocolVersion)) return false;
  const auto version = static_cast<int>(value["protocolVersion"]);
  if (version < 1 || !keys(value, {"protocolVersion", "commandId", "expectedRevision", "operation"},
                          version >= 3 ? std::initializer_list<juce::String>{"projectId"}
                                                           : std::initializer_list<juce::String>{}) ||
      !identifier(value["commandId"]) || value["commandId"].toString() != id ||
      !integer(value["expectedRevision"], static_cast<double>(revision)) ||
      !value["operation"].isObject() || !identifier(value["operation"]["type"])) return false;
  // 이전 프로젝트의 완료 기록도 보관하므로 현재 프로젝트와의 일치는 POST 경계에서 검사한다.
  return version < 3 || validBridgeProjectId(value["projectId"]);
}
} // namespace

bool validBridgeProjectId(const juce::var &value) {
  if (!value.isString()) return false;
  const auto id = value.toString();
  return id.startsWith("bridge-") && id.length() == 39 &&
         id.substring(7).containsOnly("0123456789abcdef");
}

bool withinJsonDepth(const juce::String &text) {
  int depth = 0;
  bool quoted = false, escaped = false;
  for (auto cursor = text.getCharPointer(); !cursor.isEmpty(); ++cursor) {
    const auto character = *cursor;
    if (quoted) {
      if (escaped) escaped = false;
      else if (character == '\\') escaped = true;
      else if (character == '"') quoted = false;
    } else if (character == '"') quoted = true;
    else if (character == '{' || character == '[') {
      if (++depth > maximumJsonDepth) return false;
    } else if (character == '}' || character == ']') {
      if (--depth < 0) return false;
    }
  }
  return depth == 0 && !quoted;
}

size_t commandRecordBytes(const juce::String &body, const juce::var &result) {
  return body.getNumBytesAsUTF8() + juce::JSON::toString(result, true).getNumBytesAsUTF8();
}

bool validStoredCommandLedger(const juce::var &records, juce::int64 revision, size_t &bytes) {
  bytes = 0;
  if (!records.isArray() || static_cast<size_t>(records.size()) > maximumCommandRecords) return false;
  std::set<juce::String> ids;
  for (const auto &entry : *records.getArray()) {
    const auto result = entry["result"];
    const auto id = result["commandId"].toString();
    const auto status = result["status"].toString();
    const auto failed = status == "failed";
    if (!keys(entry, {"body", "result"}) || !entry["body"].isString() ||
        !keys(result, {"commandId", "status", "revision"}, failed ? std::initializer_list<juce::String>{"code", "message", "rollback"}
                                                                  : std::initializer_list<juce::String>{}) ||
        !identifier(result["commandId"]) || !result["status"].isString() ||
        (status != "applied" && status != "pending" && !failed) ||
        !integer(result["revision"], static_cast<double>(revision)) || !ids.insert(id).second ||
        (failed && (!identifier(result["code"]) || !result["message"].isString())) ||
        (result.hasProperty("rollback") && (!result["rollback"].isString() ||
            (result["rollback"].toString() != "restored" && result["rollback"].toString() != "unverified"))) ||
        juce::JSON::toString(result, true).getNumBytesAsUTF8() > maximumCommandResultBytes ||
        !storedBody(entry["body"].toString(), id, revision)) return false;
    if (failed && (!result.hasProperty("code") || !result.hasProperty("message"))) return false;
    bytes += commandRecordBytes(entry["body"].toString(), result);
    if (bytes > maximumCommandLedgerBytes) return false;
  }
  return true;
}

bool validStoredProjectEnvelope(const juce::var &document) {
  if (!keys(document, {"storageVersion", "revision", "engine", "commands"},
             {"sampleAssetId", "history", "projectId", "projectProvenance"}) ||
      (document.hasProperty("projectProvenance") && !validProjectProvenance(document["projectProvenance"])) ||
      !integer(document["storageVersion"], 2) || static_cast<int>(document["storageVersion"]) < 1 ||
      !integer(document["revision"], 9007199254740991.0) || !document["engine"].isObject() ||
      (document.hasProperty("projectId") && !validBridgeProjectId(document["projectId"]))) return false;
  size_t bytes = 0;
  return validStoredCommandLedger(document["commands"], static_cast<juce::int64>(document["revision"]), bytes);
}
} // namespace ayotbi
