#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_cryptography/juce_cryptography.h>
#include <map>

namespace ayotbi {
struct AssetReply {
  int status;
  juce::var body;
};

struct StoredAsset {
  juce::String id, name;
  juce::File file;
  juce::int64 byteLength = 0;
};

class AssetStore {
public:
  explicit AssetStore(const juce::File &projectDirectory);
  ~AssetStore();
  AssetReply handle(const juce::String &path, const juce::var &input);
  juce::Result importFile(const juce::File &source, StoredAsset &asset);
  juce::Result find(const juce::String &id, StoredAsset &asset) const;
  juce::String nameForSampleFileName(const juce::String &fileName) const;
  juce::var metadataSnapshot() const;
  void invalidateMetadata() { cachedMetadata = juce::var(); }
  juce::var metadataFor(const juce::String &) const;
  juce::Result setMetadata(const juce::String &, const juce::var &);
  void clearUploads();
  void removeExpiredUploads();
  static constexpr juce::int64 maximumBytes = 64 * 1024 * 1024;
  static constexpr int chunkBytes = 64 * 1024;

private:
  struct Upload {
    juce::String id, name, expectedHash;
    juce::File file;
    juce::int64 byteLength = 0, receivedBytes = 0;
    double expiresAt = 0;
  };
  juce::Result commit(const juce::File &source, const juce::String &name,
                      const juce::String &expectedHash, StoredAsset &asset);
  juce::Result validateWave(const juce::File &file) const;
  juce::File blobs, metadata, pending;
  mutable juce::Time metadataStamp;
  mutable juce::var cachedMetadata;
  std::map<juce::String, Upload> uploads;
  std::map<juce::String, juce::var> completed;
};
} // namespace ayotbi
