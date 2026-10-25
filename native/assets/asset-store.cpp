#include "asset-store.h"
#include "asset-metadata.h"
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace ayotbi {
namespace {
juce::var object(std::initializer_list<std::pair<juce::String, juce::var>> fields) {
  auto *value = new juce::DynamicObject();
  for (const auto &[key, entry] : fields)
    value->setProperty(key, entry);
  return value;
}
AssetReply failed(int status, const juce::String &code, const juce::String &message) {
  return {status, object({{"code", code}, {"message", message}})};
}
bool keys(const juce::var &value, std::initializer_list<juce::String> expected) {
  auto *fields = value.getDynamicObject();
  if (!fields || fields->getProperties().size() != static_cast<int>(expected.size()))
    return false;
  for (const auto &key : expected)
    if (!fields->hasProperty(key))
      return false;
  return true;
}
bool integer(const juce::var &value, juce::int64 maximum) {
  return (value.isInt() || value.isInt64()) && static_cast<juce::int64>(value) >= 0 &&
         static_cast<juce::int64>(value) <= maximum;
}
bool hash(const juce::String &value) {
  return value.length() == 64 && value.containsOnly("0123456789abcdef");
}
juce::var assetValue(const StoredAsset &asset) {
  return object({{"assetId", asset.id}, {"name", asset.name}, {"byteLength", asset.byteLength}});
}
bool syncFile(const juce::File &file) {
  const auto descriptor = ::open(file.getFullPathName().toRawUTF8(), O_RDONLY);
  if (descriptor < 0)
    return false;
  const auto result = ::fsync(descriptor) == 0;
  ::close(descriptor);
  return result;
}
} // namespace

AssetStore::AssetStore(const juce::File &directory)
    : blobs(directory.getChildFile("blobs")), metadata(directory.getChildFile("asset-metadata")),
      pending(directory.getChildFile("uploads")) {
  for (auto folder : {blobs, metadata, pending}) {
    folder.createDirectory();
    chmod(folder.getFullPathName().toRawUTF8(), 0700);
  }
  // 재시작 후 미완료 전송은 지우고 완료한 원본만 유지한다.
  for (const auto &file : pending.findChildFiles(juce::File::findFiles, false))
    file.deleteFile();
}

AssetStore::~AssetStore() {
  clearUploads();
}

void AssetStore::clearUploads() {
  for (const auto &[id, upload] : uploads)
    upload.file.deleteFile();
  uploads.clear();
  completed.clear();
}

void AssetStore::removeExpiredUploads() {
  const auto now = juce::Time::getMillisecondCounterHiRes();
  for (auto entry = uploads.begin(); entry != uploads.end();) {
    if (entry->second.expiresAt > now) {
      ++entry;
      continue;
    }
    entry->second.file.deleteFile();
    entry = uploads.erase(entry);
  }
}

juce::Result AssetStore::validateWave(const juce::File &file) const {
  if (file.getSize() <= 0 || file.getSize() > maximumBytes)
    return juce::Result::fail(juce::String::fromUTF8("64MB 이하 WAV가 필요합니다."));
  juce::WavAudioFormat format;
  std::unique_ptr<juce::AudioFormatReader> reader(format.createReaderFor(file.createInputStream().release(), true));
  if (!reader || reader->sampleRate != 48000 || reader->numChannels < 1 ||
      reader->numChannels > 2 || reader->lengthInSamples <= 0 ||
      reader->lengthInSamples > 48000 * 120)
    return juce::Result::fail(juce::String::fromUTF8("48kHz, 모노 또는 스테레오, 120초 이하 WAV가 필요합니다."));
  return juce::Result::ok();
}

juce::Result AssetStore::commit(const juce::File &source, const juce::String &name,
                               const juce::String &expectedHash, StoredAsset &asset) {
  auto validation = validateWave(source);
  if (validation.failed())
    return validation;
  const auto id = juce::SHA256(source).toHexString();
  if (expectedHash.isNotEmpty() && expectedHash != id)
    return juce::Result::fail(juce::String::fromUTF8("파일 체크섬이 일치하지 않습니다. 다시 가져와 주세요."));
  const auto target = blobs.getChildFile(id + ".wav");
  if (target.existsAsFile()) {
    if (target.getSize() != source.getSize() || juce::SHA256(target).toHexString() != id)
      return juce::Result::fail(juce::String::fromUTF8("보관한 원본이 변경됐습니다. 원본을 보존하고 복구해 주세요."));
  } else {
    juce::int64 storedBytes = 0;
    for (const auto &file : blobs.findChildFiles(juce::File::findFiles, false, "*.wav"))
      storedBytes += file.getSize();
    if (storedBytes + source.getSize() > 512 * 1024 * 1024)
      return juce::Result::fail(juce::String::fromUTF8("프로젝트 원본 보관 한도 512MB에 도달했습니다."));
    const auto temporary = pending.getNonexistentChildFile("import", ".wav", false);
    if (!source.copyFileTo(temporary))
      return juce::Result::fail(juce::String::fromUTF8("원본을 프로젝트에 복사하지 못했습니다."));
    chmod(temporary.getFullPathName().toRawUTF8(), 0600);
    // 복사 중 원본이 바뀌면 완료한 자산으로 등록하지 않는다.
    if (juce::SHA256(temporary).toHexString() != id || !syncFile(temporary) ||
        !temporary.moveFileTo(target)) {
      temporary.deleteFile();
      return juce::Result::fail(juce::String::fromUTF8("원본 보관을 완료하지 못했습니다."));
    }
  }
  const auto label = metadata.getChildFile(id + ".json");
  if (!label.existsAsFile()) {
    const auto temporary = pending.getNonexistentChildFile("metadata", ".json", false);
    if (!temporary.replaceWithText(juce::JSON::toString(object({{"name", name}}))))
      return juce::Result::fail(juce::String::fromUTF8("원본 이름을 저장하지 못했습니다."));
    chmod(temporary.getFullPathName().toRawUTF8(), 0600);
    if (!syncFile(temporary) || !temporary.moveFileTo(label)) {
      temporary.deleteFile();
      return juce::Result::fail(juce::String::fromUTF8("원본 이름 저장을 완료하지 못했습니다."));
    }
  }
  syncFile(blobs);
  syncFile(metadata);
  return find(id, asset);
}

juce::Result AssetStore::importFile(const juce::File &source, StoredAsset &asset) {
  if (!source.hasFileExtension("wav"))
    return juce::Result::fail(juce::String::fromUTF8("WAV 파일을 선택해 주세요."));
  return commit(source, source.getFileName(), {}, asset);
}

juce::Result AssetStore::find(const juce::String &id, StoredAsset &asset) const {
  if (!hash(id))
    return juce::Result::fail(juce::String::fromUTF8("올바른 원본 식별자가 필요합니다."));
  const auto file = blobs.getChildFile(id + ".wav");
  if (!file.existsAsFile() || juce::SHA256(file).toHexString() != id)
    return juce::Result::fail(juce::String::fromUTF8("보관한 원본이 없거나 체크섬이 다릅니다."));
  const auto name = juce::JSON::parse(metadata.getChildFile(id + ".json"))["name"].toString();
  asset = {id, name.isEmpty() ? "sample.wav" : name, file, file.getSize()};
  return juce::Result::ok();
}

juce::String AssetStore::nameForSampleFileName(const juce::String &fileName) const {
  const auto id = fileName.dropLastCharacters(4);
  if (!fileName.endsWith(".wav") || !hash(id))
    return fileName;
  const auto name = juce::JSON::parse(metadata.getChildFile(id + ".json"))["name"].toString();
  return name.isEmpty() ? fileName : name;
}

juce::var AssetStore::metadataFor(const juce::String &id) const {
  auto saved = juce::JSON::parse(metadata.getChildFile(id + ".json"));
  return object({{"sourceBpm", saved["sourceBpm"]}, {"rights", saved.hasProperty("rights") ? saved["rights"] : emptyAssetMetadata()["rights"]}});
}
juce::var AssetStore::metadataSnapshot() const {
  const auto stamp = metadata.getLastModificationTime();
  if (!cachedMetadata.isVoid() && stamp == metadataStamp) return cachedMetadata;
  juce::Array<juce::var> list;
  for (const auto &file : metadata.findChildFiles(juce::File::findFiles, false, "*.json")) {
    const auto id = file.getFileNameWithoutExtension(); if (!hash(id) || !blobs.getChildFile(id + ".wav").existsAsFile()) continue;
    auto saved = juce::JSON::parse(file); auto info = metadataFor(id);
    if (!validAssetMetadataValue(info)) continue;
    list.add(object({{"assetId", id}, {"name", saved["name"].toString()}, {"sourceBpm", info["sourceBpm"]}, {"rights", info["rights"]}}));
  }
  cachedMetadata = list; metadataStamp = stamp; return cachedMetadata;
}
juce::Result AssetStore::setMetadata(const juce::String &id, const juce::var &info) {
  if (!hash(id) || !validAssetMetadataValue(info)) return juce::Result::fail("Invalid asset metadata");
  StoredAsset asset; auto found = find(id, asset); if (found.failed()) return found;
  auto value = object({{"name", asset.name}, {"sourceBpm", info["sourceBpm"]}, {"rights", info["rights"]}});
  const auto temporary = pending.getNonexistentChildFile("metadata", ".json", false);
  if (!temporary.replaceWithText(juce::JSON::toString(value))) return juce::Result::fail("Cannot save asset metadata");
  chmod(temporary.getFullPathName().toRawUTF8(), 0600);
  if (!syncFile(temporary) || !temporary.moveFileTo(metadata.getChildFile(id + ".json"))) { temporary.deleteFile(); return juce::Result::fail("Cannot commit asset metadata"); }
  cachedMetadata = juce::var(); syncFile(metadata); return juce::Result::ok();
}

AssetReply AssetStore::handle(const juce::String &path, const juce::var &input) {
  removeExpiredUploads();
  if (path == "/assets/uploads") {
    const auto id = input["uploadId"].toString(), name = input["name"].toString();
    if (!keys(input, {"uploadId", "name", "byteLength", "sha256"}) || !input["uploadId"].isString() ||
        id.isEmpty() || id.length() > 64 || !id.containsOnly("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-") ||
        !input["name"].isString() || name.isEmpty() || name.length() > 255 ||
        name.containsAnyOf("/\\") || !name.endsWithIgnoreCase(".wav") ||
        !integer(input["byteLength"], maximumBytes) || static_cast<juce::int64>(input["byteLength"]) == 0 ||
        !input["sha256"].isString() || !hash(input["sha256"].toString()))
      return failed(400, "INVALID_UPLOAD", juce::String::fromUTF8("지원하는 WAV 파일 정보가 필요합니다."));
    if (completed.contains(id))
      return failed(409, "UPLOAD_ID_REUSED", juce::String::fromUTF8("새 파일 전송 식별자를 사용해 주세요."));
    if (auto found = uploads.find(id); found != uploads.end()) {
      const auto &upload = found->second;
      if (upload.name != name || upload.byteLength != static_cast<juce::int64>(input["byteLength"]) || upload.expectedHash != input["sha256"].toString())
        return failed(409, "UPLOAD_ID_REUSED", juce::String::fromUTF8("다른 파일에 같은 전송 식별자를 사용할 수 없습니다."));
      return {200, object({{"uploadId", id}, {"receivedBytes", upload.receivedBytes}})};
    }
    if (!uploads.empty() || completed.size() >= 128)
      return failed(409, "UPLOAD_LIMIT", juce::String::fromUTF8("진행 중인 파일 전송을 마친 뒤 다시 가져와 주세요."));
    const auto file = pending.getChildFile(id + ".wav");
    if (file.create().failed())
      return failed(507, "ASSET_SAVE_FAILED", juce::String::fromUTF8("파일 전송 공간을 만들지 못했습니다."));
    chmod(file.getFullPathName().toRawUTF8(), 0600);
    uploads[id] = {id, name, input["sha256"].toString(), file,
                   static_cast<juce::int64>(input["byteLength"]), 0,
                   juce::Time::getMillisecondCounterHiRes() + 5 * 60 * 1000};
    return {200, object({{"uploadId", id}, {"receivedBytes", 0}})};
  }
  const auto parts = juce::StringArray::fromTokens(path, "/", "");
  if (parts.size() != 5 || parts[0].isNotEmpty() || parts[1] != "assets" || parts[2] != "uploads")
    return failed(404, "NOT_FOUND", juce::String::fromUTF8("지원하지 않는 파일 전송 요청입니다."));
  const auto id = parts[3], action = parts[4];
  if (action == "complete" && keys(input, {})) {
    if (auto found = completed.find(id); found != completed.end())
      return {200, found->second};
  }
  const auto found = uploads.find(id);
  if (found == uploads.end())
    return failed(404, "UPLOAD_UNKNOWN", juce::String::fromUTF8("파일 전송을 처음부터 다시 시작해 주세요."));
  auto &upload = found->second;
  if (action == "cancel" && keys(input, {})) {
    upload.file.deleteFile();
    uploads.erase(found);
    return {200, object({{"cancelled", true}})};
  }
  if (action == "chunks") {
    if (!keys(input, {"offset", "dataBase64"}) || !integer(input["offset"], upload.byteLength) ||
        !input["dataBase64"].isString() || input["dataBase64"].toString().length() > 4 * ((chunkBytes + 2) / 3))
      return failed(400, "INVALID_CHUNK", juce::String::fromUTF8("지원하는 파일 조각 형식이 필요합니다."));
    juce::MemoryOutputStream decoded;
    if (!juce::Base64::convertFromBase64(decoded, input["dataBase64"].toString()) || decoded.getDataSize() == 0 || decoded.getDataSize() > chunkBytes)
      return failed(400, "INVALID_CHUNK", juce::String::fromUTF8("파일 조각을 읽지 못했습니다."));
    const auto offset = static_cast<juce::int64>(input["offset"]);
    const auto count = static_cast<juce::int64>(decoded.getDataSize());
    if (offset + count > upload.byteLength || offset > upload.receivedBytes)
      return failed(409, "CHUNK_ORDER", juce::String::fromUTF8("파일 조각 순서와 크기를 확인해 주세요."));
    if (offset < upload.receivedBytes) {
      auto stream = upload.file.createInputStream();
      juce::MemoryBlock previous(static_cast<size_t>(count));
      if (offset + count > upload.receivedBytes || !stream || !stream->setPosition(offset) ||
          stream->read(previous.getData(), static_cast<int>(count)) != count ||
          std::memcmp(previous.getData(), decoded.getData(), static_cast<size_t>(count)) != 0)
        return failed(409, "CHUNK_REUSED", juce::String::fromUTF8("재전송한 파일 조각의 내용이 다릅니다."));
    } else {
      auto output = upload.file.createOutputStream();
      if (!output || !output->setPosition(offset) || !output->write(decoded.getData(), static_cast<size_t>(count)))
        return failed(507, "ASSET_SAVE_FAILED", juce::String::fromUTF8("파일 조각을 저장하지 못했습니다."));
      output->flush();
      if (output->getStatus().failed())
        return failed(507, "ASSET_SAVE_FAILED", juce::String::fromUTF8("파일 조각 저장을 완료하지 못했습니다."));
      upload.receivedBytes += count;
    }
    upload.expiresAt = juce::Time::getMillisecondCounterHiRes() + 5 * 60 * 1000;
    return {200, object({{"uploadId", id}, {"receivedBytes", upload.receivedBytes}})};
  }
  if (action == "complete" && keys(input, {})) {
    if (upload.receivedBytes != upload.byteLength)
      return failed(409, "UPLOAD_INCOMPLETE", juce::String::fromUTF8("모든 파일 조각을 보낸 뒤 완료해 주세요."));
    StoredAsset asset;
    const auto result = commit(upload.file, upload.name, upload.expectedHash, asset);
    upload.file.deleteFile();
    uploads.erase(found);
    if (result.failed())
      return failed(422, "ASSET_INVALID", result.getErrorMessage());
    const auto response = assetValue(asset);
    completed[id] = response;
    return {200, response};
  }
  return failed(400, "INVALID_UPLOAD", juce::String::fromUTF8("지원하는 파일 전송 요청이 필요합니다."));
}
} // namespace ayotbi
