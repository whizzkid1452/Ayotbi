#include "../plugin-host/host-events.h"
#include "../ai-plan/ai-plan.h"
#include "bridge-session.h"
#include "../assets/asset-metadata.h"
#include <cmath>
#include <cstdio>
#include <fcntl.h>
#include <random>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace ayotbi {
namespace {
constexpr int protocolVersion = bridgeProtocolVersion;
juce::String secret() {
  std::random_device random;
  juce::String value;
  for (int index = 0; index < 8; ++index)
    value += juce::String::toHexString(random()).paddedLeft('0', 8);
  return value;
}
bool keys(const juce::var &value, std::initializer_list<juce::String> expected) {
  auto *entry = value.getDynamicObject();
  if (!entry || entry->getProperties().size() != static_cast<int>(expected.size()))
    return false;
  for (const auto &key : expected)
    if (!entry->hasProperty(key))
      return false;
  return true;
}
bool integer(const juce::var &value, double maximum) {
  if (!value.isInt() && !value.isInt64() && !value.isDouble())
    return false;
  const auto number = static_cast<double>(value);
  return std::isfinite(number) && number >= 0 && number <= maximum && std::floor(number) == number;
}
bool normalized(const juce::var &value) {
  return (value.isDouble() || value.isInt() || value.isInt64()) &&
         std::isfinite(static_cast<double>(value)) && static_cast<double>(value) >= 0 &&
         static_cast<double>(value) <= 1;
}
bool supportedEngineFields(const juce::var &state, const juce::var &supported, bool checkpoint = false) {
  const auto *fields = state.getDynamicObject();
  if (!fields) return false;
  for (const auto &entry : fields->getProperties())
    if (!supported.hasProperty(entry.name) && !(checkpoint && entry.name == juce::Identifier("sampleAssetId"))) return false;
  return state["pluginPath"].isString() && state["pluginState"].isString() &&
         normalized(state["outputGain"]) && state["bypassed"].isBool();
}
} // namespace

Reply failure(int status, const juce::String &code, const juce::String &message) {
  return {status, object({{"code", code}, {"message", message}})};
}

bool isValidCommand(const juce::var &command) {
  if (!keys(command, {"protocolVersion", "projectId", "commandId", "expectedRevision", "operation"}) ||
      !integer(command["protocolVersion"], protocolVersion) ||
      static_cast<int>(command["protocolVersion"]) != protocolVersion || !command["commandId"].isString() ||
      command["commandId"].toString().isEmpty() || command["commandId"].toString().length() > 128 ||
      !validBridgeProjectId(command["projectId"]) || !integer(command["expectedRevision"], 9007199254740991.0))
    return false;
  const auto operation = command["operation"];
  const auto type = operation["type"].toString();
  if (type == "project.applyAiPlan") return keys(operation, {"type", "plan"}) && validAiPlan(operation["plan"]);
  if (type.startsWith("mixer.") || type.startsWith("track.")) return validMixerOperation(operation);
  if (type == "sample.setEdits") {
    SampleEdits edits;
    return keys(operation, {"type", "edits"}) && readSampleEdits(operation["edits"], edits);
  }
  if (type.startsWith("branch.")) return validBranchOperation(operation);
  if (type == "lock.set") return validIntentLockOperation(operation);
  if (type.startsWith("sequence.")) return validSequenceOperation(operation);
  if (type == "output.setGain")
    return keys(operation, {"type", "value"}) && normalized(operation["value"]);
  if (type == "asset.setMetadata")
    return keys(operation, {"type", "assetId", "metadata"}) && operation["assetId"].isString() && operation["assetId"].toString().length() == 64 && operation["assetId"].toString().containsOnly("0123456789abcdef") && validAssetMetadataValue(operation["metadata"]);
  if (type == "sample.useAsset")
    return keys(operation, {"type", "assetId"}) && operation["assetId"].isString() &&
           operation["assetId"].toString().length() == 64 &&
           operation["assetId"].toString().containsOnly("0123456789abcdef");
  if (type == "plugin.setParameter")
    return keys(operation, {"type", "index", "value"}) && integer(operation["index"], 65535) &&
           normalized(operation["value"]);
  if (type == "plugin.setBypass")
    return keys(operation, {"type", "bypassed"}) && operation["bypassed"].isBool();
  return keys(operation, {"type"}) &&
         (type == "transport.play" || type == "transport.stop" || type == "sample.choose" ||
          type == "plugin.choose" || type == "plugin.openEditor" || type == "plugin.remove" || type == "project.undo" ||
          type == "project.redo" || type == "project.exportWav" ||
          type == "project.savePackage" || type == "project.openPackage" || type == "project.exportDocument" || type == "project.importDocument");
}

BridgeSession::BridgeSession(juce::File folder, juce::String allowedOrigin)
    : origin(std::move(allowedOrigin)), directory(std::move(folder)), assets(directory) {
  setPluginHostEventDirectory(directory);
  engine->setAssetResolver([this](const juce::String &id, juce::String &error) {
    StoredAsset asset;
    const auto found = assets.find(id, asset);
    if (found.failed()) error = found.getErrorMessage();
    return asset.file;
  });
  directory.createDirectory();
  chmod(directory.getFullPathName().toRawUTF8(), 0700);
  const auto file = directory.getChildFile("project.json");
  if (file.existsAsFile()) {
    juce::var saved;
    juce::String text;
    const auto bounded = file.getSize() > 0 && file.getSize() <= maximumProjectDocumentBytes;
    if (bounded) text = file.loadFileAsString();
    const auto parsed = bounded && withinJsonDepth(text) ? juce::JSON::parse(text, saved)
        : juce::Result::fail("document limits");
    const auto supportedState = engine->persistentState();
    bool supportedFields = supportedEngineFields(saved["engine"], supportedState);
    for (const auto &key : {"undo", "redo"})
      if (const auto *entries = saved["history"][key].getArray())
        for (const auto &checkpoint : *entries)
          supportedFields = supportedFields && supportedEngineFields(checkpoint, supportedState, true);
    if (parsed.failed() || !validStoredProjectEnvelope(saved) || !supportedFields || (static_cast<int>(saved["storageVersion"]) != 1 &&
         static_cast<int>(saved["storageVersion"]) != 2) ||
        !integer(saved["revision"], 9007199254740991.0) || !saved["engine"].isObject() ||
        (static_cast<int>(saved["storageVersion"]) == 2 &&
         (!saved["sampleAssetId"].isString() || saved["engine"].hasProperty("samplePath"))) ||
        (static_cast<int>(saved["storageVersion"]) == 1 &&
         saved["engine"].hasProperty("samplePath") && !saved["engine"]["samplePath"].isString())) {
      storageWritable = false;
      lastError =
          juce::String::fromUTF8("저장 문서가 잘못됐습니다. 원본을 보존하고 복구를 중단했습니다.");
    } else {
      if (saved.hasProperty("history") && !restoreHistory(saved["history"], static_cast<int>(saved["storageVersion"]) == 1)) {
        storageWritable = false;
        lastError = juce::String::fromUTF8("편집 이력이 잘못됐습니다. 원본 저장 파일을 보존했습니다.");
      }
      if (saved.hasProperty("projectProvenance")) {
        if (!validProjectProvenance(saved["projectProvenance"])) { storageWritable = false; lastError = "Project provenance is invalid"; }
        else projectProvenance = saved["projectProvenance"];
      }
      revision = static_cast<juce::int64>(saved["revision"]);
      if (validBridgeProjectId(saved["projectId"]))
        projectId = saved["projectId"].toString();
      auto restoredState = saved["engine"].clone();
      juce::String restoreError;
      const auto legacy = static_cast<int>(saved["storageVersion"]) == 1;
      const auto savedSample = legacy ? restoredState["samplePath"].toString() : saved["sampleAssetId"].toString();
      if (savedSample.isNotEmpty()) {
        StoredAsset asset;
        const auto imported = legacy ? assets.importFile(juce::File(savedSample), asset)
                                     : assets.find(savedSample, asset);
        if (imported.failed())
          restoreError = imported.getErrorMessage();
        else
          restoredState.getDynamicObject()->setProperty("samplePath", asset.file.getFullPathName());
      } else
        restoredState.getDynamicObject()->setProperty("samplePath", "");
      if (restoreError.isEmpty()) {
        if (engine->needsSamplePreparation(restoredState) || engine->needsSequencePreparation(restoredState)) {
          projectRestoring = true;
          initialRestoreState = restoredState.clone();
        } else
          restoreError = engine->restore(restoredState);
      }
      if (restoreError.isNotEmpty()) {
        storageWritable = false;
        lastError = restoreError;
      } else if (legacy && !directory.getChildFile("project.phase0-backup.json").existsAsFile()) {
        const auto backup = directory.getChildFile("project.phase0-backup.json");
        if (!file.copyFileTo(backup)) {
          storageWritable = false;
          lastError = juce::String::fromUTF8("기존 프로젝트를 백업하지 못해 저장 형식 전환을 중단했습니다.");
        } else
          chmod(backup.getFullPathName().toRawUTF8(), 0600);
      }
      if (auto *savedCommands = saved["commands"].getArray())
        for (const auto &entry : *savedCommands) {
          const auto id = entry["result"]["commandId"].toString();
          results[id] = entry["result"];
          if (results[id]["status"].toString() == "pending")
            results[id] = object({{"commandId", id}, {"status", "failed"}, {"revision", revision},
                                  {"code", "RENDER_INTERRUPTED"},
                                  {"message", juce::String::fromUTF8("변환 중 브리지가 종료돼 적용하지 않았습니다.")}});
          commandBodies[id] = entry["body"].toString();
          commandLedgerBytes += commandRecordBytes(commandBodies[id], results[id]);
        }
    }
  }
  lastPersistedState = projectRestoring ? initialRestoreState.clone() : engine->persistentState();
  if (storageWritable && !projectRestoring && file.existsAsFile() && !persist()) {
    storageWritable = false;
    lastError = juce::String::fromUTF8("프로젝트 원본 보관 상태를 저장하지 못했습니다.");
  }
  rotatePairing();
  if (projectRestoring)
    startInitialAudioRestore();
}

BridgeSession::~BridgeSession() {
  alive->store(false);
  engine->stopComparison();
  branchComparison.reset();
  chooser.reset();
  if (exportJob)
    exportJob->cancel();
  if (exportWorker.joinable())
    exportWorker.join();
  exportJob.reset();
  packageCancelled->store(true);
  if (packageWorker.joinable())
    packageWorker.join();
}

void BridgeSession::startAudioDevice(const juce::String &outputDevice) {
  snapshotBeforeDeviceStart = engine->snapshot();
  deviceStarting = true;
  // 드라이버 응답이 멈춰도 연결 승인·정지·종료 화면은 메시지 스레드에 남긴다.
  std::thread([audio = engine, active = alive, state = this, outputDevice] {
    const auto error = audio->startDevice(outputDevice);
    juce::MessageManager::callAsync([audio, active, state, error] {
      if (!active->load())
        return;
      state->deviceStarting = false;
      if (error.isNotEmpty())
        state->lastError = error;
      if (state->initialPreparedAudio)
        state->finishInitialAudioRestore();
    });
  }).detach();
}

void BridgeSession::rotatePairing() {
  std::random_device random;
  pairingCode = juce::String(random() % 100000000).paddedLeft('0', 8);
  pairingExpires = juce::Time::getMillisecondCounterHiRes() + 5 * 60 * 1000;
  attempts = 0;
  auto file = directory.getChildFile("pairing.json");
  file.replaceWithText(
      juce::JSON::toString(object({{"code", pairingCode}, {"origin", origin}, {"port", 45821}})));
  chmod(file.getFullPathName().toRawUTF8(), 0600);
}

void BridgeSession::revokeSession() {
  engine->stopComparison();
  branchPreview.clear();
  if (branchComparison) branchComparison->cancel();
  assets.clearUploads();
  token.clear();
  sessionExpires = 0;
  rotatePairing();
}

juce::var BridgeSession::snapshot() const {
  auto state = deviceStarting ? snapshotBeforeDeviceStart.clone() : engine->snapshot();
  auto *data = state.getDynamicObject();
  if (auto *sample = state["sample"].getDynamicObject()) {
    sample->setProperty("assetId", sample->getProperty("name").toString().dropLastCharacters(4));
    sample->setProperty("name", assets.nameForSampleFileName(sample->getProperty("name").toString()));
  }
  data->setProperty("protocolVersion", protocolVersion);
  data->setProperty("projectId", projectId);
  data->setProperty("assetMetadata", assets.metadataSnapshot());
  data->setProperty("projectFilesKind", projectFilesKind);
  data->setProperty("projectFilesStatus", projectFilesStatus);
  data->setProperty("revision", revision);
  data->setProperty("canUndo", history.canUndo());
  data->setProperty("canRedo", history.canRedo());
  data->setProperty("exportStatus", exportStatus);
  data->setProperty("preparingSample", projectRestoring || pendingSampleEditId.isNotEmpty());
  data->setProperty("branch", branchComparison ? branchComparison->snapshot(engine->isComparing() ? branchPreview : juce::String()) : juce::var());
  data->setProperty("recoveryRequired", !storageWritable);
  data->setProperty("lastError",
                    projectRestoring ? juce::String::fromUTF8("프로젝트의 소리를 복원하고 있습니다. 잠시 기다려 주세요.") : deviceStarting
                        ? juce::String::fromUTF8("오디오 장치 연결 확인 중입니다. 응답이 없으면 "
                                                 "출력 장치를 지정해 다시 실행해 주세요.")
                        : lastError);
  return state;
}

juce::var BridgeSession::storedDocument(const juce::var &engineState) const {
  juce::Array<juce::var> commands;
  for (const auto &[id, result] : results)
    commands.add(object({{"body", commandBodies.at(id)}, {"result", result}}));
  auto provenance = projectProvenance.clone();
  auto *recipes = provenance.getDynamicObject()->getProperty("candidateRecipes").getArray();
  std::set<juce::String> recorded;
  for (const auto &entry : *recipes) recorded.insert(entry["commandId"].toString());
  for (const auto &entry : commands) {
    const auto command = juce::JSON::parse(entry["body"].toString());
    const auto op = command["operation"];
    if (op["type"].toString() == "branch.select" && entry["result"]["status"].toString() == "applied" &&
        recorded.insert(command["commandId"].toString()).second)
      recipes->add(object({{"commandId", command["commandId"]}, {"candidateId", op["candidateId"]}, {"recipe", op["recipe"]}}));
  }
  auto state = engineState.isObject() ? engineState.clone() : engine->persistentState();
  const auto samplePath = state["samplePath"].toString();
  const auto assetId = samplePath.isEmpty() ? juce::String() : juce::File(samplePath).getFileNameWithoutExtension();
  state.getDynamicObject()->removeProperty("samplePath");
  return object({{"storageVersion", 2},
                 {"projectId", projectId},
                 {"revision", revision},
{"sampleAssetId", assetId},
                 {"engine", state},
                 {"history", serializedHistory()},
                 {"projectProvenance", provenance},
                 {"commands", commands}});
}

juce::var BridgeSession::serializedHistory() const {
  auto value = history.serialize().clone();
  for (const auto &key : {"undo", "redo"}) {
    for (auto &checkpoint : *value[key].getArray()) {
      auto *state = checkpoint.getDynamicObject();
      const auto path = checkpoint["samplePath"].toString();
      state->setProperty("sampleAssetId", path.isEmpty() ? juce::String() : juce::File(path).getFileNameWithoutExtension());
      state->removeProperty("samplePath");
    }
  }
  return value;
}

bool BridgeSession::restoreHistory(const juce::var &saved, bool legacy) {
  if (!saved.isObject() || !saved["undo"].isArray() || !saved["redo"].isArray() ||
      saved["undo"].size() + saved["redo"].size() > static_cast<int>(ProjectHistory::maximumEntries) ||
      juce::JSON::toString(saved, true).getNumBytesAsUTF8() > ProjectHistory::maximumBytes)
    return false;
  auto value = saved.clone();
  std::map<juce::String, juce::String> resolved;
  for (const auto &key : {"undo", "redo"}) {
    for (auto &checkpoint : *value[key].getArray()) {
      auto *state = checkpoint.getDynamicObject();
      if (!state || !(legacy ? checkpoint["samplePath"] : checkpoint["sampleAssetId"]).isString() ||
          (!legacy && checkpoint.hasProperty("samplePath")))
        return false;
      const auto reference = (legacy ? checkpoint["samplePath"] : checkpoint["sampleAssetId"]).toString();
      juce::String path;
      if (reference.isNotEmpty()) {
        if (resolved.contains(reference)) path = resolved.at(reference);
        else {
          StoredAsset asset;
          const auto result = legacy ? assets.importFile(juce::File(reference), asset) : assets.find(reference, asset);
          if (result.failed()) return false;
          path = asset.file.getFullPathName();
          resolved[reference] = path;
        }
      }
      state->setProperty("samplePath", path);
      state->removeProperty("sampleAssetId");
    }
  }
  return history.restore(value);
}

bool BridgeSession::persist() {
  if (!storageWritable || projectRestoring || engine->hostFailed())
    return false;
  const auto failed = [this] {
    storageWritable = false;
    engine->setPlaying(false);
    engine->closeEditor();
    for (int track = 0; track < sequenceTrackCount; ++track) engine->closeTrackEditor(track);
    lastError = juce::String::fromUTF8("저장을 확인하지 못해 추가 편집을 중단했습니다. 마지막 저장 파일을 보존했습니다.");
    return false;
  };
  commandLedgerBytes = 0;
  for (const auto &[id, result] : results) {
    const auto &body = commandBodies.at(id);
    if (body.getNumBytesAsUTF8() > maximumCommandBodyBytes ||
        juce::JSON::toString(result, true).getNumBytesAsUTF8() > maximumCommandResultBytes) return failed();
    commandLedgerBytes += commandRecordBytes(body, result);
  }
  if (results.size() > maximumCommandRecords || commandLedgerBytes > maximumCommandLedgerBytes) return failed();
  const auto nextState = engine->persistentState();
  if (engine->hostFailed()) return false;
  const auto serialized = juce::JSON::toString(storedDocument(nextState));
  if (serialized.getNumBytesAsUTF8() > static_cast<size_t>(maximumProjectDocumentBytes) || !withinJsonDepth(serialized)) return failed();
  const auto temporary = directory.getChildFile("project.pending.json");
  const auto target = directory.getChildFile("project.json");
  if (engine->hostFailed()) return false;
  if (!temporary.replaceWithText(serialized))
    return failed();
  chmod(temporary.getFullPathName().toRawUTF8(), 0600);
  const auto descriptor = ::open(temporary.getFullPathName().toRawUTF8(), O_RDONLY);
  if (descriptor < 0)
    return failed();
  const auto synced = ::fsync(descriptor) == 0;
  ::close(descriptor);
  if (engine->hostFailed()) { temporary.deleteFile(); return false; }
  if (!synced || std::rename(temporary.getFullPathName().toRawUTF8(),
                             target.getFullPathName().toRawUTF8()) != 0)
    return failed();
  const auto directoryDescriptor = ::open(directory.getFullPathName().toRawUTF8(), O_RDONLY);
  if (directoryDescriptor < 0) return failed();
  const auto directorySynced = ::fsync(directoryDescriptor) == 0;
  ::close(directoryDescriptor);
  if (!directorySynced) return failed();
  lastPersistedState = nextState;
  return true;
}

Reply BridgeSession::handle(const juce::String &method, const juce::String &path,
                            const juce::String &requestOrigin, const juce::String &authorization,
                            const juce::String &body) {
  if (requestOrigin != origin)
    return failure(403, "ORIGIN_DENIED", juce::String::fromUTF8("허용하지 않은 사이트입니다."));
  if (method == "OPTIONS")
    return {204, juce::var()};
  if (path == "/health" && method == "GET")
    return {200, object({{"protocolVersion", protocolVersion}, {"name", "Ayotbi Bridge"},
                         {"preparingSample", projectRestoring || pendingSampleEditId.isNotEmpty()}})};
  if (path == "/pair" && method == "POST") {
    juce::var input;
    if (juce::JSON::parse(body, input).failed() || !keys(input, {"protocolVersion", "code"}) ||
        !integer(input["protocolVersion"], protocolVersion) || static_cast<int>(input["protocolVersion"]) != protocolVersion ||
        !input["code"].isString())
      return failure(400, "INVALID_REQUEST",
                     juce::String::fromUTF8("연결 요청 형식이 잘못됐습니다."));
    if (++attempts > 5 || juce::Time::getMillisecondCounterHiRes() > pairingExpires)
      return failure(429, "PAIRING_EXPIRED",
                     juce::String::fromUTF8("브리지에서 연결 코드를 새로 발급해 주세요."));
    if (input["code"].toString() != pairingCode)
      return failure(401, "PAIRING_DENIED", juce::String::fromUTF8("연결 코드를 확인해 주세요."));
    assets.clearUploads();
    token = secret();
    sessionExpires = juce::Time::getMillisecondCounterHiRes() + 30 * 60 * 1000;
    pairingExpires = 0;
    return {200, object({{"token", token}, {"protocolVersion", protocolVersion}, {"expiresInSeconds", 1800}})};
  }
  if (token.isEmpty() || authorization != "Bearer " + token ||
      juce::Time::getMillisecondCounterHiRes() > sessionExpires)
    return failure(401, "SESSION_EXPIRED",
                   juce::String::fromUTF8("브리지 연결을 다시 승인해 주세요."));
  if (path.startsWith("/assets/uploads") && method == "POST") {
    if (packageBusy)
      return failure(409, "JOB_RUNNING", juce::String::fromUTF8("프로젝트 파일 작업을 마친 뒤 원본을 가져와 주세요."));
    if (!storageWritable)
      return failure(409, "RECOVERY_REQUIRED", juce::String::fromUTF8("기존 프로젝트를 복구한 뒤 파일을 가져와 주세요."));
    juce::var input;
    if (juce::JSON::parse(body, input).failed())
      return failure(400, "INVALID_UPLOAD", juce::String::fromUTF8("파일 전송 요청을 읽지 못했습니다."));
    const auto result = assets.handle(path, input);
    return {result.status, result.body};
  }
  if (path == "/snapshot" && method == "GET")
    return {200, snapshot()};
  if (path == "/commands" && method == "POST") {
    juce::var input;
    if (body.getNumBytesAsUTF8() > maximumCommandBodyBytes || !withinJsonDepth(body) ||
        juce::JSON::parse(body, input).failed() || !isValidCommand(input))
      return failure(400, "INVALID_COMMAND",
                     juce::String::fromUTF8("지원하는 명령 형식과 값이 필요합니다."));
    return applyCommand(input);
  }
  if (path.startsWith("/commands/") && method == "GET") {
    const auto found = results.find(path.substring(10));
    if (found == results.end())
      return failure(
          404, "COMMAND_UNKNOWN",
          juce::String::fromUTF8("완료 기록이 없습니다. 새 명령으로 자동 재실행하지 마세요."));
    return {200, found->second};
  }
  return failure(404, "NOT_FOUND", juce::String::fromUTF8("지원하지 않는 요청입니다."));
}

std::optional<Reply> BridgeSession::checkCommandContext(const juce::var &command, const juce::String &originalBody) {
  if (command["projectId"].toString() != projectId)
    return failure(409, "PROJECT_CONFLICT", juce::String::fromUTF8("다른 프로젝트의 명령입니다. 현재 프로젝트를 확인해 주세요."));
  const auto id = command["commandId"].toString();
  const auto body = originalBody.isEmpty() ? juce::JSON::toString(command, true) : originalBody;
  if (const auto found = results.find(id); found != results.end()) {
    if (commandBodies[id] != body)
      return failure(409, "COMMAND_ID_REUSED",
                     juce::String::fromUTF8("다른 내용에 같은 명령 ID를 사용할 수 없습니다."));
    return Reply{200, found->second};
  }
  if (deviceStarting)
    return failure(409, "DEVICE_CONNECTING", juce::String::fromUTF8("오디오 장치 연결이 끝난 뒤 편집해 주세요."));
  const auto type = command["operation"]["type"].toString();
  if (!storageWritable && type != "project.openPackage" && type != "project.importDocument") {
    if (type == "transport.stop") {
      engine->setPlaying(false);
      // 읽기 전용에서는 새 기록도 쓰지 않는다. 정지는 같은 소리를 다시 실행하지 않는다.
      return Reply{200, object({{"commandId", id}, {"status", "applied"}, {"revision", revision}})};
    }
    return failure(409, "RECOVERY_REQUIRED", juce::String::fromUTF8("기존 저장 파일을 보존하고 복구한 뒤 편집해 주세요."));
  }
  if (static_cast<juce::int64>(command["expectedRevision"]) != revision)
    return failure(409, "REVISION_CONFLICT",
                   juce::String::fromUTF8("최신 상태를 확인한 뒤 다시 편집해 주세요."));
  if (results.size() >= maximumCommandRecords)
    return failure(409, "SESSION_LIMIT",
                   juce::String::fromUTF8("프로젝트 명령 기록 한도에 도달했습니다."));
  if (body.getNumBytesAsUTF8() > maximumCommandBodyBytes ||
      commandLedgerBytes + body.getNumBytesAsUTF8() + maximumCommandResultBytes > maximumCommandLedgerBytes)
    return failure(409, "SESSION_BYTES_LIMIT", juce::String::fromUTF8("프로젝트 명령 기록의 용량 한도에 도달했습니다. 기존 결과는 계속 조회할 수 있습니다."));
  if (revision == 9007199254740991LL)
    return failure(409, "REVISION_EXHAUSTED",
                   juce::String::fromUTF8("프로젝트 리비전 한도에 도달했습니다."));
  return {};
}

Reply BridgeSession::applyCommand(const juce::var &command) {
  if (const auto reply = checkCommandContext(command)) return *reply;
  if (command["operation"]["type"].toString() == "project.applyAiPlan")
    return applyTrustedPlan(command, IntentEditSource::Ai);
  const auto id = command["commandId"].toString();
  const auto body = juce::JSON::toString(command, true);
  const auto operation = command["operation"];
  const auto type = operation["type"].toString();
  if (engine->hostFailed() && type == "transport.stop") {
    engine->setPlaying(false);
    return {200, object({{"commandId", id}, {"status", "applied"}, {"revision", revision}})};
  }
  const auto permitsHostRepair = type == "transport.stop" || type == "plugin.remove" || type == "plugin.choose" || type == "track.removePlugin" || type == "track.choosePlugin" || type == "project.openPackage" || type == "project.importDocument" || type == "project.undo" || type == "branch.cancel" || type == "branch.stopPreview";
  if (engine->hostFailed() && !permitsHostRepair)
    return failure(409, "PLUGIN_HOST_FAILED", juce::String::fromUTF8("플러그인 호스트가 응답하지 않습니다. 플러그인을 제거한 뒤 다시 선택해 주세요."));
  if (type.startsWith("branch.")) return applyBranchCommand(command);
  const IntentExecutionContext directContext{IntentEditSource::Direct, true, 1, (type == "project.openPackage" || type == "project.importDocument")};
  const auto permission = engine->checkIntentOperation(operation, directContext);
  if (permission != IntentGuardResult::Allowed)
    return failure(409, permission == IntentGuardResult::Locked ? "LOCKED" :
                         permission == IntentGuardResult::TargetNotFound ? "TARGET_NOT_FOUND" :
                         permission == IntentGuardResult::ExplicitActionRequired ? "EXPLICIT_ACTION_REQUIRED" : "UNKNOWN_EDIT_EFFECT",
                   intentGuardMessage(permission));
  const auto previous = engine->persistentState();
  if (engine->hostFailed() && !permitsHostRepair)
    return failure(409, "PLUGIN_HOST_FAILED", juce::String::fromUTF8("플러그인 상태를 확인하지 못해 편집을 중단했습니다."));
  if ((projectRestoring || pendingSampleEditId.isNotEmpty() || packageBusy) && type == "transport.stop") {
    engine->setPlaying(false);
    auto result = object({{"commandId", id}, {"status", "applied"}, {"revision", revision}});
    results[id] = result;
    commandBodies[id] = body;
    if (storageWritable && !projectRestoring && !persist())
      return failure(507, "SAVE_FAILED", juce::String::fromUTF8("정지는 적용했지만 명령 기록 저장에 실패했습니다."));
    return {200, result};
  }
  if (projectRestoring || pendingSampleEditId.isNotEmpty() || packageBusy)
    return failure(409, "JOB_RUNNING", juce::String::fromUTF8("샘플 변환이 끝난 뒤 편집해 주세요."));
  if (type == "project.savePackage" || type == "project.openPackage" || type == "project.exportDocument" || type == "project.importDocument") {
    if (exportJob)
      return failure(409, "JOB_RUNNING", juce::String::fromUTF8("WAV 저장이 끝난 뒤 프로젝트 백업을 처리해 주세요."));
    if (chooserOpen)
      return failure(409, "CHOOSER_OPEN", juce::String::fromUTF8("이미 열린 파일 선택기를 완료해 주세요."));
    chooseProjectPackage(type == "project.openPackage" || type == "project.importDocument", type == "project.exportDocument" || type == "project.importDocument");
    auto result = object({{"commandId", id}, {"status", "applied"}, {"revision", revision}});
    results[id] = result;
    commandBodies[id] = body;
    if (storageWritable && !engine->hostFailed() && !persist())
      return failure(507, "SAVE_FAILED", juce::String::fromUTF8("파일 선택은 시작했지만 명령 기록을 저장하지 못했습니다."));
    return {200, result};
  }
  if (type == "asset.setMetadata") {
    const auto assetId = operation["assetId"].toString();
    const auto previousMetadata = assets.metadataFor(assetId);
    auto saved = assets.setMetadata(assetId, operation["metadata"]);
    if (saved.failed()) return failure(422, "ASSET_METADATA_REJECTED", saved.getErrorMessage());
    const auto previousRevision = revision;
    ++revision;
    auto result = object({{"commandId", id}, {"status", "applied"}, {"revision", revision}});
    results[id] = result; commandBodies[id] = body;
    if (!persist()) {
      const auto restored = assets.setMetadata(assetId, previousMetadata);
      revision = previousRevision; results.erase(id); commandBodies.erase(id);
      return failure(507, "SAVE_FAILED", restored.wasOk() ? "Asset metadata save failed; previous metadata restored" : "Asset metadata rollback could not be verified");
    }
    return {200, result};
  }
  if (type == "sample.setEdits")
    return startSampleEdit(command, previous);
  if (type.startsWith("sequence."))
    return startSequenceEdit(command, previous);
  if (type == "lock.set") {
    const auto error = engine->setIntentLock(operation, directContext);
    if (error.isNotEmpty()) return failure(409, "LOCK_CHANGE_REJECTED", error);
  } else if (type == "track.choosePlugin") {
    if (chooserOpen) return failure(409, "CHOOSER_OPEN", juce::String::fromUTF8("열린 파일 선택기를 먼저 완료해 주세요."));
    chooseFile(true, static_cast<int>(operation["trackIndex"]));
  } else if (type.startsWith("track.") || type.startsWith("mixer.")) {
    const auto error = engine->editMixer(operation);
    if (error.isNotEmpty()) return failure(409, "MIXER_EDIT_REJECTED", error);
  } else if (type == "plugin.remove") {
    engine->removeMasterPlugin();
  } else if (type == "transport.play") {
    if (!engine->hasPlayableContent())
      return failure(409, "SAMPLE_REQUIRED", juce::String::fromUTF8("재생할 샘플 또는 패턴을 먼저 준비해 주세요."));
    engine->setPlaying(true);
  } else if (type == "sample.useAsset") {
    StoredAsset asset;
    const auto found = assets.find(operation["assetId"].toString(), asset);
    if (found.failed())
      return failure(409, "ASSET_UNAVAILABLE", found.getErrorMessage());
    const auto error = engine->loadSample(asset.file);
    if (error.isNotEmpty())
      return failure(422, "ASSET_INVALID", error);
  } else if (type == "transport.stop")
    engine->setPlaying(false);
  else if (type == "output.setGain")
    engine->setGain(static_cast<float>(operation["value"]));
  else if (type == "plugin.setParameter") {
    if (!engine->setParameter(static_cast<int>(operation["index"]),
                              static_cast<float>(operation["value"])))
      return failure(409, "PARAMETER_UNAVAILABLE",
                     juce::String::fromUTF8("해당 플러그인 파라미터가 없습니다."));
  } else if (type == "plugin.setBypass") {
    if (engine->snapshot()["plugin"].isVoid())
      return failure(409, "PLUGIN_REQUIRED",
                     juce::String::fromUTF8("먼저 플러그인을 선택해 주세요."));
    engine->setBypassed(static_cast<bool>(operation["bypassed"]));
  } else if (type == "plugin.openEditor") {
    if (engine->snapshot()["plugin"].isVoid())
      return failure(409, "PLUGIN_REQUIRED",
                     juce::String::fromUTF8("먼저 플러그인을 선택해 주세요."));
    engine->openEditor();
  } else if (type == "sample.choose" || type == "plugin.choose") {
    if (chooserOpen)
      return failure(409, "CHOOSER_OPEN",
                     juce::String::fromUTF8("이미 열린 파일 선택기를 완료해 주세요."));
    chooseFile(type == "plugin.choose");
  } else if (type == "project.exportWav") {
    if (!engine->hasPlayableContent())
      return failure(409, "SAMPLE_REQUIRED", juce::String::fromUTF8("먼저 WAV를 선택해 주세요."));
    if (chooserOpen || exportJob)
      return failure(409, "EXPORT_BUSY", juce::String::fromUTF8("파일 선택이나 내보내기가 끝난 뒤 다시 시도해 주세요."));
    chooseExportFile();
  } else if (type == "project.undo") {
    if (!history.canUndo())
      return failure(409, "UNDO_EMPTY", juce::String::fromUTF8("되돌릴 편집이 없습니다."));
    auto target = history.undoTarget().clone();
    const auto permission = checkIntentCheckpoint(previous, target);
    if (permission != IntentGuardResult::Allowed)
      return failure(409, "LOCKED", intentGuardMessage(permission));
    target.getDynamicObject()->setProperty("locks", previous["locks"].clone());
    if (engine->needsSamplePreparation(target) || engine->needsSequencePreparation(target))
      return startCheckpointRestore(command, target, previous, false);
    if (!restoreCheckpoint(target, previous))
      return failure(500, "RESTORE_FAILED", lastError);
    history.didUndo(previous);
  } else if (type == "project.redo") {
    if (!history.canRedo())
      return failure(409, "REDO_EMPTY", juce::String::fromUTF8("다시 실행할 편집이 없습니다."));
    auto target = history.redoTarget().clone();
    const auto permission = checkIntentCheckpoint(previous, target);
    if (permission != IntentGuardResult::Allowed)
      return failure(409, "LOCKED", intentGuardMessage(permission));
    target.getDynamicObject()->setProperty("locks", previous["locks"].clone());
    if (engine->needsSamplePreparation(target) || engine->needsSequencePreparation(target))
      return startCheckpointRestore(command, target, previous, true);
    if (!restoreCheckpoint(target, previous))
      return failure(500, "RESTORE_FAILED", lastError);
    history.didRedo(previous);
  }
  const auto editsDocument =
      type.startsWith("sequence.") || type.startsWith("mixer.") ||
      (type.startsWith("track.") && type != "track.choosePlugin" && type != "track.openPluginEditor") ||
      type == "plugin.remove" || type == "output.setGain" || type == "plugin.setParameter" || type == "plugin.setBypass" || type == "sample.useAsset";
  if (editsDocument && juce::JSON::toString(previous, true) !=
                           juce::JSON::toString(engine->persistentState(), true))
    history.record(previous);
  ++revision;
  auto result = object({{"commandId", id}, {"status", "applied"}, {"revision", revision}});
  results[id] = result;
  commandBodies[id] = body;
  if (!persist()) {
    lastError = juce::String::fromUTF8(
        "편집은 적용됐지만 저장에 실패했습니다. 이 명령 ID의 결과를 조회해 주세요.");
    return failure(507, "SAVE_FAILED", lastError);
  }
  lastError.clear();
  return {200, result};
}

void BridgeSession::startInitialAudioRestore() {
  std::thread([target = initialRestoreState.clone(), resolver = sequenceResolver(), cache = engine->sequenceCacheSnapshot(), active = alive, state = this]() mutable {
    auto prepared = std::make_shared<PreparedProjectAudio>();
    try {
      prepared->sample = AudioEngine::prepareSampleState(target);
      prepared->error = prepared->sample.error;
      if (prepared->error.isEmpty()) prepared->sequence = AudioEngine::prepareSequenceState(target, resolver, prepared->error, cache);
    } catch (const std::exception &) {
      prepared->error = juce::String::fromUTF8("프로젝트 소리를 복원할 처리 자원이 부족합니다.");
    }
    juce::MessageManager::callAsync([active, state, prepared] {
      if (!active->load())
        return;
      state->initialPreparedAudio = prepared;
      if (!state->deviceStarting)
        state->finishInitialAudioRestore();
    });
  }).detach();
}

void BridgeSession::finishInitialAudioRestore() {
  auto error = initialPreparedAudio->error;
  if (error.isEmpty())
    error = engine->restorePreparedState(initialRestoreState, std::move(initialPreparedAudio->sample), std::move(initialPreparedAudio->sequence));
  initialPreparedAudio.reset();
  initialRestoreState = juce::var();
  projectRestoring = false;
  if (error.isNotEmpty()) {
    storageWritable = false;
    engine->setPlaying(false);
    lastError = error;
    return;
  }
  lastPersistedState = engine->persistentState();
  if (storageWritable && !persist()) {
    storageWritable = false;
    lastError = juce::String::fromUTF8("복원된 프로젝트를 저장하지 못해 기존 파일을 보존했습니다.");
  }
}

Reply BridgeSession::startCheckpointRestore(const juce::var &command, const juce::var &checkpoint,
                                           const juce::var &previous, bool redo) {
  const auto id = command["commandId"].toString();
  auto result = object({{"commandId", id}, {"status", "pending"}, {"revision", revision}});
  results[id] = result;
  commandBodies[id] = juce::JSON::toString(command, true);
  if (!persist()) {
    results.erase(id);
    commandBodies.erase(id);
    return failure(507, "SAVE_FAILED", juce::String::fromUTF8("복원 기록을 저장하지 못해 시작하지 않았습니다."));
  }
  pendingSampleEditId = id;
  std::thread([target = checkpoint.clone(), previous, id, sourceRevision = revision, redo,
               resolver = sequenceResolver(), cache = engine->sequenceCacheSnapshot(), active = alive, state = this]() mutable {
    auto prepared = std::make_shared<PreparedProjectAudio>();
    try {
      prepared->sample = AudioEngine::prepareSampleState(target);
      prepared->error = prepared->sample.error;
      if (prepared->error.isEmpty()) prepared->sequence = AudioEngine::prepareSequenceState(target, resolver, prepared->error, cache);
    } catch (const std::exception &) {
      prepared->error = juce::String::fromUTF8("편집을 복원할 처리 자원이 부족합니다.");
    }
    juce::MessageManager::callAsync([active, state, id, sourceRevision, target, previous, redo, prepared] {
      if (active->load())
        state->finishCheckpointRestore(id, sourceRevision, target, previous, redo, prepared);
    });
  }).detach();
  return {202, result};
}

void BridgeSession::finishCheckpointRestore(const juce::String &id, juce::int64 sourceRevision,
                                           const juce::var &target, const juce::var &previous,
                                           bool redo, std::shared_ptr<PreparedProjectAudio> prepared) {
  if (pendingSampleEditId != id)
    return;
  pendingSampleEditId.clear();
  auto error = prepared->error;
  if (!storageWritable)
    error = juce::String::fromUTF8("저장 실패로 복원을 적용하지 않았습니다. 마지막 저장 파일을 보존했습니다.");
  if (revision != sourceRevision)
    error = juce::String::fromUTF8("복원 중 프로젝트가 바뀌어 적용하지 않았습니다.");
  if (error.isEmpty() && checkIntentCheckpoint(engine->persistentState(), target) != IntentGuardResult::Allowed)
    error = juce::String::fromUTF8("복원 중 고정한 소리에 영향을 주는 변경을 발견해 적용하지 않았습니다.");
  if (error.isEmpty()) {
    error = engine->restorePreparedState(target, std::move(prepared->sample), std::move(prepared->sequence));
    if (error.isNotEmpty()) {
      // The sample is committed only after plugin restore succeeds; rollback cannot need DSP here.
      const auto rollbackError = engine->restore(previous);
      if (rollbackError.isNotEmpty()) {
        storageWritable = false;
        engine->setPlaying(false);
        error += juce::String::fromUTF8(" 이전 플러그인 상태 복원도 실패해 편집을 중단했습니다.");
      }
    }
  }
  if (error.isNotEmpty()) {
    lastError = error;
    results[id] = object({{"commandId", id}, {"status", "failed"}, {"revision", revision},
                          {"code", "RESTORE_FAILED"}, {"message", error}});
    persist();
    return;
  }
  if (redo)
    history.didRedo(previous);
  else
    history.didUndo(previous);
  ++revision;
  results[id] = object({{"commandId", id}, {"status", "applied"}, {"revision", revision}});
  lastError.clear();
  if (!persist())
    lastError = juce::String::fromUTF8("복원은 적용했지만 저장에 실패했습니다.");
}

AudioEngine::AssetResolver BridgeSession::sequenceResolver() const {
  return [blobs = directory.getChildFile("blobs")](const juce::String &id, juce::String &error) {
    if (id.length() != 64 || !id.containsOnly("0123456789abcdef")) {
      error = juce::String::fromUTF8("올바른 프로젝트 원본 식별자가 필요합니다.");
      return juce::File();
    }
    return blobs.getChildFile(id + ".wav");
  };
}

Reply BridgeSession::startSequenceEdit(const juce::var &command, const juce::var &previous) {
  juce::String error;
  const auto target = engine->sequenceEditState(command["operation"], error);
  if (error.isNotEmpty()) return failure(409, "SEQUENCE_EDIT_REJECTED", error);
  const auto id = command["commandId"].toString();
  if (juce::JSON::toString(target["sequence"], true) == juce::JSON::toString(previous["sequence"], true)) {
    const auto result = object({{"commandId", id}, {"status", "applied"}, {"revision", revision}});
    results[id] = result;
    commandBodies[id] = juce::JSON::toString(command, true);
    if (!persist()) {
      results.erase(id);
      commandBodies.erase(id);
      return failure(507, "SAVE_FAILED", juce::String::fromUTF8("패턴 완료 기록을 저장하지 못했습니다."));
    }
    return {200, result};
  }
  auto result = object({{"commandId", id}, {"status", "pending"}, {"revision", revision}});
  results[id] = result;
  commandBodies[id] = juce::JSON::toString(command, true);
  if (!persist()) {
    results.erase(id); commandBodies.erase(id);
    return failure(507, "SAVE_FAILED", juce::String::fromUTF8("패턴 준비 기록을 저장하지 못해 시작하지 않았습니다."));
  }
  pendingSampleEditId = id;
  std::thread([target, previous, id, sourceRevision = revision, resolver = sequenceResolver(),
               cache = engine->sequenceCacheSnapshot(), active = alive, state = this] {
    auto prepared = std::make_shared<PreparedProjectAudio>();
    try {
      prepared->sequence = AudioEngine::prepareSequenceState(target, resolver, prepared->error, cache);
    } catch (const std::exception &) {
      prepared->error = juce::String::fromUTF8("패턴 소리를 준비할 처리 자원이 부족합니다.");
    }
    juce::MessageManager::callAsync([active, state, id, sourceRevision, previous, prepared] {
      if (active->load()) state->finishSequenceEdit(id, sourceRevision, previous, prepared);
    });
  }).detach();
  return {202, result};
}

void BridgeSession::finishSequenceEdit(const juce::String &id, juce::int64 sourceRevision,
  const juce::var &previous, std::shared_ptr<PreparedProjectAudio> prepared) {
  if (pendingSampleEditId != id) return;
  pendingSampleEditId.clear();
  auto error = prepared->error;
  if (!storageWritable) error = juce::String::fromUTF8("저장 실패로 패턴을 적용하지 않았습니다. 마지막 저장 파일을 보존했습니다.");
  if (sourceRevision != revision) error = juce::String::fromUTF8("준비 중 프로젝트가 바뀌어 패턴 소리를 적용하지 않았습니다.");
  if (error.isEmpty()) {
    try { engine->applyPreparedSequence(std::move(prepared->sequence)); }
    catch (const std::exception &) { error = juce::String::fromUTF8("패턴 소리를 적용할 메모리가 부족해 이전 상태를 유지했습니다."); }
  }
  if (error.isNotEmpty()) {
    lastError = error;
    results[id] = object({{"commandId", id}, {"status", "failed"}, {"revision", revision},
      {"code", "SEQUENCE_RENDER_FAILED"}, {"message", error}});
    persist(); return;
  }
  results[id] = object({{"commandId", id}, {"status", "applied"}, {"revision", revision + 1}});
  lastError.clear();
  commitNativeEdit(previous);
}

Reply BridgeSession::startSampleEdit(const juce::var &command, const juce::var &previous) {
  SampleEdits edits;
  auto source = engine->copyOriginalSamples();
  if (source.empty() || !readSampleEdits(command["operation"]["edits"], edits))
    return failure(422, "SAMPLE_EDIT_REJECTED", juce::String::fromUTF8("편집할 WAV와 유효한 값이 필요합니다."));
  const auto error = validateSampleEdits(edits, static_cast<int>(source[0].size()));
  if (!error.empty())
    return failure(422, "SAMPLE_EDIT_REJECTED", juce::String::fromUTF8(error.c_str()));
  const auto id = command["commandId"].toString();
  SampleEdits currentEdits;
  if (readSampleEdits(previous["sampleEdits"], currentEdits) && currentEdits == edits) {
    auto result = object({{"commandId", id}, {"status", "applied"}, {"revision", revision}});
    results[id] = result;
    commandBodies[id] = juce::JSON::toString(command, true);
    if (!persist()) {
      results.erase(id);
      commandBodies.erase(id);
      return failure(507, "SAVE_FAILED", juce::String::fromUTF8("명령 완료 기록을 저장하지 못했습니다."));
    }
    return {200, result};
  }
  auto result = object({{"commandId", id}, {"status", "pending"}, {"revision", revision}});
  results[id] = result;
  commandBodies[id] = juce::JSON::toString(command, true);
  if (!persist()) {
    results.erase(id);
    commandBodies.erase(id);
    return failure(507, "SAVE_FAILED", juce::String::fromUTF8("변환 복구 정보를 저장하지 못해 시작하지 않았습니다."));
  }
  pendingSampleEditId = id;
  std::thread([source = std::move(source), edits, id, sourceRevision = revision, previous,
               active = alive, state = this]() mutable {
    SampleRenderResult rendered;
    try {
      rendered = renderSample(source, edits);
    } catch (const std::exception &) {
      rendered.error = "샘플 변환에 필요한 메모리나 처리 자원이 부족합니다.";
    }
    juce::MessageManager::callAsync([active, state, id, sourceRevision, previous, edits,
                                     rendered = std::move(rendered)]() mutable {
      if (active->load())
        state->finishSampleEdit(id, sourceRevision, previous, edits, std::move(rendered));
    });
  }).detach();
  return {202, result};
}

void BridgeSession::finishSampleEdit(const juce::String &id, juce::int64 sourceRevision,
                                     const juce::var &previous, const SampleEdits &edits,
                                     SampleRenderResult rendered) {
  if (pendingSampleEditId != id)
    return;
  pendingSampleEditId.clear();
  if (!storageWritable || sourceRevision != revision || !rendered.error.empty()) {
    if (!storageWritable) rendered.error = "저장 실패로 변환 결과를 적용하지 않았습니다. 마지막 저장 파일을 보존했습니다.";
    const auto message = sourceRevision != revision
        ? juce::String::fromUTF8("변환 중 프로젝트가 바뀌어 결과를 적용하지 않았습니다.")
        : juce::String::fromUTF8(rendered.error.c_str());
    results[id] = object({{"commandId", id}, {"status", "failed"}, {"revision", revision},
                          {"code", sourceRevision != revision ? "REVISION_CONFLICT" : "SAMPLE_RENDER_FAILED"},
                          {"message", message}});
    lastError = message;
    persist();
    return;
  }
  try {
    engine->applySampleRender(std::move(rendered), edits);
  } catch (const std::exception &) {
    lastError = juce::String::fromUTF8("변환 결과를 적용할 메모리가 부족해 프로젝트를 유지했습니다.");
    results[id] = object({{"commandId", id}, {"status", "failed"}, {"revision", revision},
                          {"code", "SAMPLE_RENDER_FAILED"}, {"message", lastError}});
    persist();
    return;
  }
  results[id] = object({{"commandId", id}, {"status", "applied"}, {"revision", revision + 1}});
  lastError.clear();
  commitNativeEdit(previous);
}

void BridgeSession::chooseFile(bool isPlugin, int track) {
  chooserOpen = true;
  chooser = std::make_unique<juce::FileChooser>(
      isPlugin ? juce::String::fromUTF8("VST3 이펙트 선택")
               : juce::String::fromUTF8("48kHz WAV 선택"),
      isPlugin ? juce::File("/Library/Audio/Plug-Ins/VST3") : juce::File(),
      isPlugin ? "*.vst3" : "*.wav");
  chooser->launchAsync(juce::FileBrowserComponent::openMode |
                           juce::FileBrowserComponent::canSelectFiles |
                           (isPlugin ? juce::FileBrowserComponent::canSelectDirectories : 0),
                       [this, active = alive, isPlugin, track, expectedRevision = revision + 1](const juce::FileChooser &selected) {
                         if (!active->load()) return;
                         chooserOpen = false;
                         const auto file = selected.getResult();
                         if (file == juce::File())
                           return;
                         if (revision != expectedRevision || !storageWritable || packageBusy ||
                             projectRestoring || pendingSampleEditId.isNotEmpty()) {
                           lastError = juce::String::fromUTF8("파일을 고르는 동안 프로젝트가 바뀌었거나 저장을 확인하지 못했습니다. 상태를 확인한 뒤 다시 선택해 주세요.");
                           return;
                         }
                         if (isPlugin) {
                           const auto op = track >= 0 ? object({{"type", "track.choosePlugin"}, {"trackIndex", track}}) : object({{"type", "plugin.choose"}});
                           const auto permission = engine->checkIntentOperation(op, {IntentEditSource::Direct, true, 1});
                           if (permission != IntentGuardResult::Allowed) { lastError = intentGuardMessage(permission); return; }
                         }
                         const auto previous = engine->persistentState();
                         if (isPlugin)
                           lastError = track >= 0 ? engine->loadTrackPlugin(track, file) : engine->loadPlugin(file);
                         else {
                           StoredAsset asset;
                           const auto imported = assets.importFile(file, asset);
                           lastError = imported.failed() ? imported.getErrorMessage() : engine->loadSample(asset.file);
                         }
                         if (lastError.isEmpty())
                           commitNativeEdit(previous);
                       });
}

void BridgeSession::chooseExportFile() {
  chooserOpen = true;
  exportStatus = object({{"status", "choosing"}});
  chooser = std::make_unique<juce::FileChooser>(
      juce::String::fromUTF8("만든 소리를 WAV로 저장"),
      juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
          .getChildFile("Ayotbi-export.wav"), "*.wav");
  chooser->launchAsync(juce::FileBrowserComponent::saveMode |
                           juce::FileBrowserComponent::canSelectFiles |
                           juce::FileBrowserComponent::warnAboutOverwriting,
                       [this, active = alive](const juce::FileChooser &selected) {
    if (!active->load())
      return;
    chooserOpen = false;
    const auto chosen = selected.getResult();
    if (chosen == juce::File()) {
      exportStatus = juce::var();
      return;
    }
    if (!chosen.hasFileExtension("wav")) {
      exportStatus = object({{"status", "failed"}, {"message", juce::String::fromUTF8("파일 이름의 확장자를 .wav로 정해 다시 저장해 주세요.")}});
      return;
    }
    if (!storageWritable || projectRestoring || pendingSampleEditId.isNotEmpty() || packageBusy) {
      exportStatus = object({{"status", "failed"}, {"message", juce::String::fromUTF8("샘플 준비가 끝난 뒤 다시 내보내 주세요.")}});
      return;
    }
    const auto destination = chosen;
    pollPluginChanges();
    const auto sourceRevision = revision;
    juce::String error;
    try {
      exportJob = prepareOfflineRender(engine->captureOfflineRender(), error);
    } catch (...) {
      error = juce::String::fromUTF8("내보내기용 오디오와 플러그인을 준비하지 못했습니다.");
    }
    if (!exportJob) {
      exportStatus = object({{"status", "failed"}, {"message", error}});
      return;
    }
    if (exportWorker.joinable())
      exportWorker.join();
    exportStatus = object({{"status", "rendering"}, {"sourceRevision", sourceRevision}});
    exportWorker = std::thread([this, active, job = exportJob, destination, sourceRevision] {
      OfflineRenderResult result;
      try {
        result = job->render(destination);
      } catch (...) {
        result.message = juce::String::fromUTF8("내보내기 중 오류가 발생했습니다. 기존 WAV는 보존됩니다.");
      }
      juce::MessageManager::callAsync([this, active, job, destination, sourceRevision, result] {
        if (!active->load())
          return;
        if (result.succeeded)
          exportStatus = object({{"status", "succeeded"},
                                 {"sourceRevision", sourceRevision},
                                 {"fileName", destination.getFileName()},
                                 {"frames", result.frames},
                                 {"peak", result.peak},
                                 {"clippedSamples", result.clippedSamples},
                                 {"tailTruncated", result.tailTruncated}});
        else
          exportStatus = object({{"status", "failed"}, {"message", result.message}});
        exportJob.reset();
      });
    });
  });
}

void BridgeSession::commitNativeEdit(const juce::var &previous) {
  if (juce::JSON::toString(previous, true) ==
      juce::JSON::toString(engine->persistentState(), true))
    return;
  if (revision == 9007199254740991LL) {
    if (engine->needsSamplePreparation(previous) || engine->needsSequencePreparation(previous)) {
      initialRestoreState = previous.clone();
      projectRestoring = true;
      startInitialAudioRestore();
    } else
      restoreCheckpoint(previous, engine->persistentState());
    lastError = juce::String::fromUTF8("프로젝트 리비전 한도에 도달했습니다.");
    return;
  }
  history.record(previous);
  ++revision;
  if (!persist())
    lastError = juce::String::fromUTF8("로컬 변경 저장에 실패했습니다.");
}

bool BridgeSession::restoreCheckpoint(const juce::var &target, const juce::var &previous) {
  if (engine->needsSamplePreparation(target) || engine->needsSequencePreparation(target)) {
    lastError = juce::String::fromUTF8("프로젝트 소리는 비동기 준비가 끝난 뒤 복원할 수 있습니다.");
    return false;
  }
  const auto error = engine->restore(target);
  if (error.isEmpty())
    return true;
  const auto rollbackError = engine->restore(previous);
  lastError = error;
  if (rollbackError.isNotEmpty()) {
    storageWritable = false;
    engine->setPlaying(false);
    lastError += juce::String::fromUTF8(" 이전 상태 복원도 실패해 편집을 중단했습니다: ") + rollbackError;
  }
  return false;
}

void BridgeSession::pollPluginChanges() {
  assets.removeExpiredUploads();
  if (branchComparison) branchComparison->poll();
  if (pendingBranchSelection.isNotEmpty()) {
    const auto found = results.find(pendingBranchSelection);
    if (found != results.end() && found->second["status"].toString() != "pending") {
      if (found->second["status"].toString() == "applied" && branchComparison) branchComparison->selected();
      pendingBranchSelection.clear();
    }
  }
  if (deviceStarting || projectRestoring)
    return;
  if (engine->hostFailed()) { engine->setPlaying(false); lastError = juce::String::fromUTF8("플러그인 호스트가 응답하지 않아 재생을 멈췄습니다. 기존 저장 상태는 보존했습니다: ") + engine->pluginHostError(); return; }
  if (engine->consumePluginChange() && storageWritable) {
    const auto permission = engine->checkIntentPluginChanges(engine->changedTrackMask());
    if (permission == IntentGuardResult::Allowed)
      commitNativeEdit(lastPersistedState);
    else {
      engine->setPlaying(false);
      const auto error = engine->restore(lastPersistedState);
      lastError = juce::String::fromUTF8("고정한 소리에 영향을 주는 외부 플러그인 변경을 감지해 재생을 멈추고 이전 상태로 복원했습니다.");
      if (error.isNotEmpty()) {
        storageWritable = false;
        lastError = juce::String::fromUTF8("고정한 플러그인 상태 복원에 실패해 편집을 중단했습니다: ") + error;
      }
    }
  }
}
} // namespace ayotbi
