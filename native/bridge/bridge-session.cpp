#include "bridge-session.h"
#include <cmath>
#include <cstdio>
#include <fcntl.h>
#include <random>
#include <sys/stat.h>
#include <unistd.h>

namespace ayotbi {
namespace {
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
} // namespace

Reply failure(int status, const juce::String &code, const juce::String &message) {
  return {status, object({{"code", code}, {"message", message}})};
}

bool isValidCommand(const juce::var &command) {
  if (!keys(command, {"protocolVersion", "commandId", "expectedRevision", "operation"}) ||
      !integer(command["protocolVersion"], 1) ||
      static_cast<int>(command["protocolVersion"]) != 1 || !command["commandId"].isString() ||
      command["commandId"].toString().isEmpty() || command["commandId"].toString().length() > 128 ||
      !integer(command["expectedRevision"], 9007199254740991.0))
    return false;
  const auto operation = command["operation"];
  const auto type = operation["type"].toString();
  if (type == "output.setGain")
    return keys(operation, {"type", "value"}) && normalized(operation["value"]);
  if (type == "plugin.setParameter")
    return keys(operation, {"type", "index", "value"}) && integer(operation["index"], 65535) &&
           normalized(operation["value"]);
  if (type == "plugin.setBypass")
    return keys(operation, {"type", "bypassed"}) && operation["bypassed"].isBool();
  return keys(operation, {"type"}) &&
         (type == "transport.play" || type == "transport.stop" || type == "sample.choose" ||
          type == "plugin.choose" || type == "plugin.openEditor" || type == "project.undo");
}

BridgeSession::BridgeSession(juce::File folder, juce::String allowedOrigin, bool useDevice)
    : origin(std::move(allowedOrigin)), directory(std::move(folder)) {
  directory.createDirectory();
  chmod(directory.getFullPathName().toRawUTF8(), 0700);
  if (useDevice)
    lastError = engine.startDevice();
  const auto file = directory.getChildFile("project.json");
  if (file.existsAsFile()) {
    juce::var saved;
    const auto parsed = juce::JSON::parse(file.loadFileAsString(), saved);
    if (parsed.failed() || !saved.isObject() || static_cast<int>(saved["storageVersion"]) != 1 ||
        !integer(saved["revision"], 9007199254740991.0) || !saved["engine"].isObject()) {
      storageWritable = false;
      lastError = "저장 문서가 잘못됐습니다. 원본을 보존하고 복구를 중단했습니다.";
    } else {
      revision = static_cast<juce::int64>(saved["revision"]);
      const auto error = engine.restore(saved["engine"]);
      if (error.isNotEmpty()) {
        storageWritable = false;
        lastError = error;
      }
      if (auto *savedCommands = saved["commands"].getArray())
        for (const auto &entry : *savedCommands) {
          const auto id = entry["result"]["commandId"].toString();
          results[id] = entry["result"];
          commandBodies[id] = entry["body"].toString();
        }
    }
  }
  lastPersistedState = engine.persistentState();
  rotatePairing();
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
  token.clear();
  sessionExpires = 0;
  rotatePairing();
}

juce::var BridgeSession::snapshot() const {
  auto state = engine.snapshot();
  auto *data = state.getDynamicObject();
  data->setProperty("protocolVersion", 1);
  data->setProperty("projectId", "phase0");
  data->setProperty("revision", revision);
  data->setProperty("canUndo", !undo.empty());
  data->setProperty("lastError", lastError);
  return state;
}

juce::var BridgeSession::storedDocument() const {
  juce::Array<juce::var> commands;
  for (const auto &[id, result] : results)
    commands.add(object({{"body", commandBodies.at(id)}, {"result", result}}));
  return object({{"storageVersion", 1},
                 {"revision", revision},
                 {"engine", engine.persistentState()},
                 {"commands", commands}});
}

bool BridgeSession::persist() {
  if (!storageWritable)
    return false;
  const auto temporary = directory.getChildFile("project.pending.json");
  const auto target = directory.getChildFile("project.json");
  if (!temporary.replaceWithText(juce::JSON::toString(storedDocument())))
    return false;
  chmod(temporary.getFullPathName().toRawUTF8(), 0600);
  const auto descriptor = ::open(temporary.getFullPathName().toRawUTF8(), O_RDONLY);
  if (descriptor < 0)
    return false;
  const auto synced = ::fsync(descriptor) == 0;
  ::close(descriptor);
  if (!synced || std::rename(temporary.getFullPathName().toRawUTF8(),
                             target.getFullPathName().toRawUTF8()) != 0)
    return false;
  lastPersistedState = engine.persistentState();
  return true;
}

Reply BridgeSession::handle(const juce::String &method, const juce::String &path,
                            const juce::String &requestOrigin, const juce::String &authorization,
                            const juce::String &body) {
  if (requestOrigin != origin)
    return failure(403, "ORIGIN_DENIED", "허용하지 않은 사이트입니다.");
  if (method == "OPTIONS")
    return {204, juce::var()};
  if (path == "/health" && method == "GET")
    return {200, object({{"protocolVersion", 1}, {"name", "Ayotbi Bridge"}})};
  if (path == "/pair" && method == "POST") {
    juce::var input;
    if (juce::JSON::parse(body, input).failed() || !keys(input, {"protocolVersion", "code"}) ||
        !integer(input["protocolVersion"], 1) || static_cast<int>(input["protocolVersion"]) != 1 ||
        !input["code"].isString())
      return failure(400, "INVALID_REQUEST", "연결 요청 형식이 잘못됐습니다.");
    if (++attempts > 5 || juce::Time::getMillisecondCounterHiRes() > pairingExpires)
      return failure(429, "PAIRING_EXPIRED", "브리지에서 연결 코드를 새로 발급해 주세요.");
    if (input["code"].toString() != pairingCode)
      return failure(401, "PAIRING_DENIED", "연결 코드를 확인해 주세요.");
    token = secret();
    sessionExpires = juce::Time::getMillisecondCounterHiRes() + 30 * 60 * 1000;
    pairingExpires = 0;
    return {200, object({{"token", token}, {"protocolVersion", 1}, {"expiresInSeconds", 1800}})};
  }
  if (token.isEmpty() || authorization != "Bearer " + token ||
      juce::Time::getMillisecondCounterHiRes() > sessionExpires)
    return failure(401, "SESSION_EXPIRED", "브리지 연결을 다시 승인해 주세요.");
  if (path == "/snapshot" && method == "GET")
    return {200, snapshot()};
  if (path == "/commands" && method == "POST") {
    juce::var input;
    if (juce::JSON::parse(body, input).failed() || !isValidCommand(input))
      return failure(400, "INVALID_COMMAND", "지원하는 명령 형식과 값이 필요합니다.");
    return applyCommand(input);
  }
  if (path.startsWith("/commands/") && method == "GET") {
    const auto found = results.find(path.substring(10));
    if (found == results.end())
      return failure(404, "COMMAND_UNKNOWN",
                     "완료 기록이 없습니다. 새 명령으로 자동 재실행하지 마세요.");
    return {200, found->second};
  }
  return failure(404, "NOT_FOUND", "지원하지 않는 요청입니다.");
}

Reply BridgeSession::applyCommand(const juce::var &command) {
  if (!storageWritable)
    return failure(409, "RECOVERY_REQUIRED", "기존 저장 파일을 보존하고 복구한 뒤 편집해 주세요.");
  const auto id = command["commandId"].toString();
  const auto body = juce::JSON::toString(command, true);
  if (const auto found = results.find(id); found != results.end()) {
    if (commandBodies[id] != body)
      return failure(409, "COMMAND_ID_REUSED", "다른 내용에 같은 명령 ID를 사용할 수 없습니다.");
    return {200, found->second};
  }
  if (static_cast<juce::int64>(command["expectedRevision"]) != revision)
    return failure(409, "REVISION_CONFLICT", "최신 상태를 확인한 뒤 다시 편집해 주세요.");
  if (results.size() >= 2048)
    return failure(409, "SESSION_LIMIT", "Phase 0 명령 기록 한도에 도달했습니다.");
  const auto operation = command["operation"];
  const auto type = operation["type"].toString();
  const auto previous = engine.persistentState();
  if (type == "transport.play") {
    if (!engine.hasSample())
      return failure(409, "SAMPLE_REQUIRED", "먼저 WAV를 선택해 주세요.");
    engine.setPlaying(true);
  } else if (type == "transport.stop")
    engine.setPlaying(false);
  else if (type == "output.setGain")
    engine.setGain(static_cast<float>(operation["value"]));
  else if (type == "plugin.setParameter") {
    if (!engine.setParameter(static_cast<int>(operation["index"]),
                             static_cast<float>(operation["value"])))
      return failure(409, "PARAMETER_UNAVAILABLE", "해당 플러그인 파라미터가 없습니다.");
  } else if (type == "plugin.setBypass") {
    if (engine.snapshot()["plugin"].isVoid())
      return failure(409, "PLUGIN_REQUIRED", "먼저 플러그인을 선택해 주세요.");
    engine.setBypassed(static_cast<bool>(operation["bypassed"]));
  } else if (type == "plugin.openEditor") {
    if (engine.snapshot()["plugin"].isVoid())
      return failure(409, "PLUGIN_REQUIRED", "먼저 플러그인을 선택해 주세요.");
    engine.openEditor();
  } else if (type == "sample.choose" || type == "plugin.choose") {
    if (chooserOpen)
      return failure(409, "CHOOSER_OPEN", "이미 열린 파일 선택기를 완료해 주세요.");
    chooseFile(type == "plugin.choose");
  } else if (type == "project.undo") {
    if (undo.empty())
      return failure(409, "UNDO_EMPTY", "되돌릴 편집이 없습니다.");
    auto error = engine.restore(undo.back());
    if (error.isNotEmpty())
      return failure(500, "RESTORE_FAILED", error);
    undo.pop_back();
  }
  const auto editsDocument =
      type == "output.setGain" || type == "plugin.setParameter" || type == "plugin.setBypass";
  if (editsDocument) {
    if (undo.size() == 32)
      undo.erase(undo.begin());
    undo.push_back(previous);
  }
  ++revision;
  auto result = object({{"commandId", id}, {"status", "applied"}, {"revision", revision}});
  results[id] = result;
  commandBodies[id] = body;
  if (!persist()) {
    lastError = "편집은 적용됐지만 저장에 실패했습니다. 이 명령 ID의 결과를 조회해 주세요.";
    return failure(507, "SAVE_FAILED", lastError);
  }
  lastError.clear();
  return {200, result};
}

void BridgeSession::chooseFile(bool isPlugin) {
  chooserOpen = true;
  chooser = std::make_unique<juce::FileChooser>(
      isPlugin ? "VST3 이펙트 선택" : "48kHz WAV 선택",
      isPlugin ? juce::File("/Library/Audio/Plug-Ins/VST3") : juce::File(),
      isPlugin ? "*.vst3" : "*.wav");
  chooser->launchAsync(juce::FileBrowserComponent::openMode |
                           juce::FileBrowserComponent::canSelectFiles |
                           (isPlugin ? juce::FileBrowserComponent::canSelectDirectories : 0),
                       [this, isPlugin](const juce::FileChooser &selected) {
                         chooserOpen = false;
                         const auto file = selected.getResult();
                         if (file == juce::File())
                           return;
                         const auto previous = engine.persistentState();
                         lastError = isPlugin ? engine.loadPlugin(file) : engine.loadSample(file);
                         if (lastError.isEmpty())
                           commitNativeEdit(previous);
                       });
}

void BridgeSession::commitNativeEdit(const juce::var &previous) {
  if (undo.size() == 32)
    undo.erase(undo.begin());
  undo.push_back(previous);
  ++revision;
  if (!persist())
    lastError = "로컬 변경 저장에 실패했습니다.";
}

void BridgeSession::pollPluginChanges() {
  if (engine.consumePluginChange() && storageWritable)
    commitNativeEdit(lastPersistedState);
}
} // namespace ayotbi
