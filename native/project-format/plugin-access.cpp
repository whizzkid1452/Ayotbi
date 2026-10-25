#include "../audio-engine/plugin-state-validation.h"
#include "../plugin-host/hosted-plugin.h"
#include "project-format.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <future>
#include <juce_audio_processors/juce_audio_processors.h>
#include <set>
#include <vector>
namespace ayotbi {
namespace {
juce::var identityOf(juce::AudioPluginInstance &instance, juce::String &error) {
  juce::PluginDescription d;
  instance.fillInPluginDescription(d);
  juce::Array<juce::var> parameters;
  std::set<juce::String> ids;
  for (auto *parameter : instance.getParameters()) {
    auto *hosted = dynamic_cast<juce::HostedAudioProcessorParameter *>(parameter);
    if (!hosted || hosted->getParameterID().isEmpty() ||
        !ids.insert(hosted->getParameterID()).second) {
      error = juce::String::fromUTF8(
          "이펙트가 고유한 파라미터 ID를 제공하지 않아 보관을 중단했습니다.");
      return {};
    }
    auto *p = new juce::DynamicObject();
    p->setProperty("id", hosted->getParameterID());
    p->setProperty("value", parameter->getValue());
    parameters.add(juce::var(p));
  }
  if (d.name.isEmpty() || d.manufacturerName.isEmpty() || d.version.isEmpty()) {
    error = juce::String::fromUTF8("이펙트의 제품·제조사·버전 정보를 확인하지 못했습니다.");
    return {};
  }
  auto *o = new juce::DynamicObject();
  o->setProperty("format", "vst3");
  o->setProperty("identifierKind", "juce-vst3-uniqueId");
  o->setProperty("pluginId", juce::String::toHexString(d.uniqueId));
  o->setProperty("name", d.name);
  o->setProperty("vendor", d.manufacturerName);
  o->setProperty("version", d.version);
#if JUCE_ARM
  o->setProperty("architecture", "arm64");
#else
  o->setProperty("architecture", "x86_64");
#endif
  o->setProperty("parameters", parameters);
  return juce::var(o);
}
bool installedPath(const juce::File &file) {
  if (!file.isDirectory() || !file.hasFileExtension("vst3") || file.isSymbolicLink())
    return false;
  auto *bytes = ::realpath(file.getFullPathName().toRawUTF8(), nullptr);
  if (!bytes)
    return false;
  const juce::File canonical(juce::String::fromUTF8(bytes));
  std::free(bytes);
  for (auto root : {juce::File("/Library/Audio/Plug-Ins/VST3"),
                    juce::File::getSpecialLocation(juce::File::userHomeDirectory)
                        .getChildFile("Library/Audio/Plug-Ins/VST3")})
    if (canonical.isAChildOf(root))
      return true;
  return false;
}
struct Inspect {
  juce::String path, state, error;
  juce::var result;
};
void *inspectMain(void *data) {
  auto &work = *static_cast<Inspect *>(data);
  const juce::File file(work.path);
  if (!installedPath(file) || !isValidPluginStateEncoding(work.state)) {
    work.error = juce::String::fromUTF8("설치한 이펙트나 보관한 상태를 확인하지 못했습니다.");
    return nullptr;
  }
  auto instance = createHostedPlugin(file, 48000, 256, true, work.error);
  if (!instance || hostedPluginFailed(instance.get())) {
    if (instance)
      work.error = hostedPluginError(instance.get());
    return nullptr;
  }
  juce::MemoryBlock state;
  state.fromBase64Encoding(work.state);
  instance->setStateInformation(state.getData(), static_cast<int>(state.getSize()));
  if (hostedPluginFailed(instance.get())) {
    work.error = hostedPluginError(instance.get());
    return nullptr;
  }
  work.result = identityOf(*instance, work.error);
  if (hostedPluginFailed(instance.get()))
    work.error = hostedPluginError(instance.get());
  return nullptr;
}
struct Resolve {
  juce::var identity;
  juce::File candidate;
  juce::String path, error;
};
void *resolveMain(void *data) {
  auto &work = *static_cast<Resolve *>(data);
  if (!installedPath(work.candidate))
    return nullptr;
  host::WorkerProcess scanner;
  if (!scanner.start(host::workerExecutable(), "scan", work.error))
    return nullptr;
  auto *request = new juce::DynamicObject();
  request->setProperty("type", "scan");
  request->setProperty("path", work.candidate.getFullPathName());
  juce::var scanned;
  if (!scanner.request(juce::var(request), scanned, 10000) || !scanned["description"].isString())
    return nullptr;
  const auto xml = juce::parseXML(scanned["description"].toString());
  juce::PluginDescription description;
  if (!xml || !description.loadFromXml(*xml) || description.pluginFormatName != "VST3" ||
      description.fileOrIdentifier != work.candidate.getFullPathName())
    return nullptr;
  if (juce::String::toHexString(description.uniqueId) == work.identity["pluginId"].toString() &&
      description.name == work.identity["name"].toString() &&
      description.manufacturerName == work.identity["vendor"].toString() &&
      description.version == work.identity["version"].toString())
    work.path = work.candidate.getFullPathName();
  return nullptr;
}

template <typename Work>
bool runOnMain(juce::MessageCallbackFunction *callback, const std::shared_ptr<Work> &work,
               const std::shared_ptr<std::atomic<bool>> &cancelled) {
  if (cancelled && cancelled->load())
    return false;
  if (juce::MessageManager::getInstance()->isThisTheMessageThread()) {
    try {
      callback(work.get());
    } catch (...) {
      work->error = juce::String::fromUTF8("이펙트 정보를 확인하지 못했습니다.");
    }
    return true;
  }
  auto done = std::make_shared<std::promise<void>>();
  auto future = done->get_future();
  juce::MessageManager::callAsync([callback, work, cancelled, done] {
    if (!cancelled || !cancelled->load()) {
      try {
        callback(work.get());
      } catch (...) {
        work->error = juce::String::fromUTF8("이펙트 정보를 확인하지 못했습니다.");
      }
    }
    done->set_value();
  });
  while (future.wait_for(std::chrono::milliseconds(50)) != std::future_status::ready)
    if (cancelled && cancelled->load())
      return false;
  return !cancelled || !cancelled->load();
}
} // namespace
ProjectPluginAccess nativeProjectPluginAccess(std::shared_ptr<std::atomic<bool>> cancelled) {
  auto known = std::make_shared<std::map<juce::String, juce::String>>();
  auto keyOf = [](const juce::var &v) {
    return juce::JSON::toString(
        juce::var(juce::Array<juce::var>{v["pluginId"], v["vendor"], v["name"], v["version"]}),
        true);
  };
  return {[cancelled, known, keyOf](const juce::String &path, const juce::String &state,
                                    juce::String &error) {
            auto work = std::make_shared<Inspect>(Inspect{path, state, {}, {}});
            if (!runOnMain(inspectMain, work, cancelled)) {
              error = juce::String::fromUTF8("이펙트 정보 확인을 취소했습니다.");
              return juce::var();
            }
            error = work->error;
            if (error.isEmpty())
              (*known)[keyOf(work->result)] = path;
            return work->result;
          },
          [cancelled, known, keyOf](const juce::var &identity, juce::String &error) {
            const auto key = keyOf(identity);
            if (known->contains(key))
              return known->at(key);
            std::vector<juce::File> candidates;
            for (auto root : {juce::File("/Library/Audio/Plug-Ins/VST3"),
                              juce::File::getSpecialLocation(juce::File::userHomeDirectory)
                                  .getChildFile("Library/Audio/Plug-Ins/VST3")})
              for (auto file : root.findChildFiles(juce::File::findDirectories, true, "*.vst3"))
                if (installedPath(file))
                  candidates.push_back(file);
            // File names only order discovery. The child-reported product ID,
            // vendor, name and version still decide whether a file can be used.
            const auto name = identity["name"].toString();
            const auto score = [&name](const juce::File &file) {
              const auto stem = file.getFileNameWithoutExtension();
              return stem.equalsIgnoreCase(name) ? 2 : stem.containsIgnoreCase(name) ? 1 : 0;
            };
            std::stable_sort(
                candidates.begin(), candidates.end(),
                [&](const auto &left, const auto &right) { return score(left) > score(right); });
            for (const auto &file : candidates) {
              if (cancelled && cancelled->load()) {
                error = juce::String::fromUTF8("이펙트 찾기를 취소했습니다.");
                return juce::String();
              }
              auto work = std::make_shared<Resolve>(Resolve{identity, file, {}, {}});
              resolveMain(work.get());
              if (work->path.isNotEmpty()) {
                (*known)[key] = work->path;
                return work->path;
              }
            }
            error = juce::String::fromUTF8("같은 제품과 버전의 이펙트가 설치되어 있지 않아 열기를 "
                                           "중단했습니다. 다른 제품으로 바꾸지 않았습니다.");
            return juce::String();
          }};
}
} // namespace ayotbi
