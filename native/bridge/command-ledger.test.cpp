#include "command-ledger.h"
#include <cassert>
#include <iostream>

using namespace ayotbi;

juce::var record(const juce::String &id = "command-1", int version = 4) {
  const auto project = version >= 3 ? ",\"projectId\":\"bridge-aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"" : juce::String();
  const auto body = "{\"protocolVersion\":" + juce::String(version) + project +
      ",\"commandId\":\"" + id + "\",\"expectedRevision\":0,\"operation\":{\"type\":\"transport.stop\"}}";
  auto value = juce::JSON::parse("{\"body\":\"\",\"result\":{\"commandId\":\"" + id + "\",\"status\":\"applied\",\"revision\":1}}");
  value.getDynamicObject()->setProperty("body", body);
  return value;
}

int main() {
  size_t bytes = 0;
  juce::Array<juce::var> valid{record("old-1", 1), record("old-2", 2), record("old-3", 3), record()};
  assert(validStoredCommandLedger(valid, 1, bytes) && bytes > 0);
  auto failed = record("atomic-failure");
  failed["result"].getDynamicObject()->setProperty("status", "failed");
  failed["result"].getDynamicObject()->setProperty("code", "AI_PLAN_FAILED");
  failed["result"].getDynamicObject()->setProperty("message", "이전 상태를 복원했습니다.");
  failed["result"].getDynamicObject()->setProperty("rollback", "restored");
  assert(validStoredCommandLedger(juce::Array<juce::var>{failed}, 1, bytes));
  failed["result"].getDynamicObject()->setProperty("rollback", "unknown");
  assert(!validStoredCommandLedger(juce::Array<juce::var>{failed}, 1, bytes));
  valid.add(record());
  assert(!validStoredCommandLedger(valid, 1, bytes));
  for (const auto &change : {"body", "result-id", "result-status", "revision", "extra", "body-depth"}) {
    auto entry = record();
    if (juce::String(change) == "body") entry.getDynamicObject()->setProperty("body", "{}");
    if (juce::String(change) == "result-id") entry["result"].getDynamicObject()->setProperty("commandId", "other");
    if (juce::String(change) == "result-status") entry["result"].getDynamicObject()->setProperty("status", "unknown");
    if (juce::String(change) == "revision") entry["result"].getDynamicObject()->setProperty("revision", 2);
    if (juce::String(change) == "extra") entry.getDynamicObject()->setProperty("ignored", true);
    if (juce::String(change) == "body-depth") entry.getDynamicObject()->setProperty("body", juce::String::repeatedString("[", 65) + "0" + juce::String::repeatedString("]", 65));
    assert(!validStoredCommandLedger(juce::Array<juce::var>{entry}, 1, bytes));
  }
  assert(withinJsonDepth("{\"quoted\":\"[\\\"{\"}"));
  assert(!withinJsonDepth(juce::String::repeatedString("[", 65) + "0" + juce::String::repeatedString("]", 65)));
  assert(validBridgeProjectId("bridge-aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"));
  assert(!validBridgeProjectId("phase0"));
  assert(!validBridgeProjectId("bridge-../outside"));
  juce::Array<juce::var> oversized;
  for (int index = 0; index < 800; ++index) {
    auto entry = record("size-" + juce::String(index), 2);
    auto body = juce::JSON::parse(entry["body"].toString());
    body["operation"].getDynamicObject()->setProperty("retainedLegacyData", juce::String::repeatedString("x", 90000));
    entry.getDynamicObject()->setProperty("body", juce::JSON::toString(body, true));
    oversized.add(entry);
  }
  assert(!validStoredCommandLedger(oversized, 1, bytes));
  assert(bytes > maximumCommandLedgerBytes);
  std::cout << "command-ledger: legacy body retention, strict records, duplicate IDs, revisions, byte limit and bounded JSON passed\n";
}
