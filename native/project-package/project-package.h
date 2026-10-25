#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_cryptography/juce_cryptography.h>
#include <atomic>

namespace ayotbi {
struct PreparedProjectPackage {
  juce::File stagingDirectory;
  juce::var document;
};

// Native bridge backups deliberately use their own format/version. They are not
// the final ayotbi.project v1 document described in MVP_PROJECT_CONTRACT.md.
class ProjectPackage {
public:
  static juce::Result write(const juce::File &destination, const juce::File &activeDirectory,
                            const juce::var &nativeDocument,
                            const std::atomic<bool> *cancelled = nullptr);
  static juce::Result prepare(const juce::File &archive, const juce::File &stagingParent,
                              PreparedProjectPackage &prepared,
                              const std::atomic<bool> *cancelled = nullptr);
  static juce::Result install(const juce::File &activeDirectory,
                              const PreparedProjectPackage &prepared, juce::File &backup);
  static juce::Result rollback(const juce::File &activeDirectory, const juce::File &backup);
  static juce::Result validateDocument(const juce::var &document, bool checkInstalledPlugins = true);
  static juce::var resolveEngineState(const juce::var &state, const juce::String &sampleAssetId,
                                      const juce::File &directory);
  static constexpr juce::int64 maximumAssetBytes = 64 * 1024 * 1024;
  static constexpr juce::int64 maximumTotalBytes = 560 * 1024 * 1024;
};
} // namespace ayotbi
