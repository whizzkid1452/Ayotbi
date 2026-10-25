#pragma once
#include <juce_core/juce_core.h>

namespace ayotbi {
constexpr int bridgeProtocolVersion = 4;
constexpr size_t maximumCommandRecords = 65536;
constexpr size_t maximumCommandLedgerBytes = 64 * 1024 * 1024;
constexpr size_t maximumCommandBodyBytes = 96 * 1024;
constexpr size_t maximumCommandResultBytes = 16 * 1024;
constexpr juce::int64 maximumProjectDocumentBytes = 128 * 1024 * 1024;
constexpr int maximumJsonDepth = 64;

bool validBridgeProjectId(const juce::var &value);
bool withinJsonDepth(const juce::String &text);
bool validStoredCommandLedger(const juce::var &records, juce::int64 revision,
                             size_t &bytes);
bool validStoredProjectEnvelope(const juce::var &document);
size_t commandRecordBytes(const juce::String &body, const juce::var &result);
} // namespace ayotbi
