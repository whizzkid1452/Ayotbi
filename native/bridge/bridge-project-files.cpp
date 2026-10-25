#include "bridge-session.h"
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace ayotbi {
struct ProjectPackageWork {
  PreparedProjectPackage package;
  PreparedSample sample, previousSample;
  std::unique_ptr<PreparedSequence> sequence, previousSequence;
  juce::String error, fileName;
  bool installed = false;
  ~ProjectPackageWork() {
    if (!installed && package.stagingDirectory != juce::File())
      package.stagingDirectory.deleteRecursively();
  }
};
namespace {
AudioEngine::AssetResolver packageResolver(const juce::File &folder) {
  return [folder](const juce::String &id, juce::String &error) {
    if (id.length() != 64 || !id.containsOnly("0123456789abcdef")) {
      error = juce::String::fromUTF8("원본 식별자가 잘못됐습니다.");
      return juce::File();
    }
    return folder.getChildFile("blobs/" + id + ".wav");
  };
}
juce::Result saveDocument(const juce::File &file, const juce::var &document) {
  if (!file.replaceWithText(juce::JSON::toString(document, true)))
    return juce::Result::fail(juce::String::fromUTF8("복구 문서를 저장하지 못했습니다."));
  chmod(file.getFullPathName().toRawUTF8(), 0600);
  const auto descriptor = ::open(file.getFullPathName().toRawUTF8(), O_RDONLY);
  if (descriptor < 0)
    return juce::Result::fail(juce::String::fromUTF8("복구 문서의 저장을 확인하지 못했습니다."));
  const auto synced = ::fsync(descriptor) == 0;
  ::close(descriptor);
  return synced ? juce::Result::ok() : juce::Result::fail(juce::String::fromUTF8("복구 문서의 저장을 완료하지 못했습니다."));
}
} // namespace

void BridgeSession::chooseProjectPackage(bool opening, bool portable) {
  packageBusy = true;
  projectFilesKind = portable ? "document-v2" : "backup";
  chooserOpen = true;
  projectFilesStatus = object({{"status", "choosing"}, {"action", opening ? "open" : "save"}});
  const auto extension = portable ? "ayotbi2" : "ayotbi";
  chooser = std::make_unique<juce::FileChooser>(
      portable ? juce::String::fromUTF8("Ayotbi 프로젝트 v2") : opening ? juce::String::fromUTF8("Ayotbi 브리지 백업 열기")
              : juce::String::fromUTF8("Ayotbi 브리지 백업 보관"),
      opening ? juce::File() : juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                                  .getChildFile("Ayotbi-project." + juce::String(extension)), "*." + juce::String(extension));
  const auto flags = opening ? juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                             : juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles |
                                   juce::FileBrowserComponent::warnAboutOverwriting;
  chooser->launchAsync(flags, [this, active = alive, opening, portable, extension](const juce::FileChooser &selected) {
    if (!active->load())
      return;
    chooserOpen = false;
    const auto file = selected.getResult();
    if (file == juce::File()) {
      packageBusy = false;
      projectFilesStatus = juce::var();
      return;
    }
    if (!file.hasFileExtension(extension)) {
      packageBusy = false;
      projectFilesStatus = object({{"status", "failed"}, {"action", opening ? "open" : "save"},
                                    {"message", juce::String::fromUTF8("선택한 작업에 맞는 프로젝트 파일 확장자를 확인해 주세요.")},
                                    {"rollback", "restored"}});
      return;
    }
    startProjectPackageJob(file, opening, portable);
  });
}

void BridgeSession::startProjectPackageJob(const juce::File &file, bool opening, bool portable) {
  projectFilesKind = portable ? "document-v2" : "backup";
  if (!opening && (!storageWritable || engine->hostFailed())) {
    packageBusy = false;
    projectFilesStatus = object({{"status", "failed"}, {"action", "save"},
      {"message", juce::String::fromUTF8("저장을 확인하지 못해 새 백업 보관을 중단했습니다. 기존 파일을 보존했습니다.")},
      {"rollback", "restored"}});
    return;
  }
  if (packageWorker.joinable())
    packageWorker.join();
  packageCancelled = std::make_shared<std::atomic<bool>>(false);
  engine->closeEditor();
  for (int track = 0; track < mixerTrackCount; ++track) engine->closeTrackEditor(track);
  pollPluginChanges();
  const auto previous = engine->persistentState();
  if (!opening && engine->hostFailed()) {
    packageBusy = false;
    projectFilesStatus = object({{"status", "failed"}, {"action", "save"}, {"rollback", "restored"},
      {"message", juce::String::fromUTF8("이펙트 상태를 확인하지 못해 내보내기를 중단했습니다. 기존 프로젝트는 보존했습니다.")}});
    return;
  }
  const auto document = storedDocument(previous);
  const auto sourceRevision = revision;
  const auto cache = engine->sequenceCacheSnapshot();
  projectFilesStatus = object({{"status", opening ? "opening" : "saving"}, {"action", opening ? "open" : "save"}});
  packageWorker = std::thread([this, active = alive, cancelled = packageCancelled, file, opening,
                                directory = directory, document, previous, sourceRevision, cache, portable] {
    auto work = std::make_shared<ProjectPackageWork>();
    work->fileName = file.getFileName();
    try {
      if (opening) {
        const auto result = portable ? ProjectFormatV2::prepare(file, directory.getParentDirectory(), work->package, nativeProjectPluginAccess(cancelled), cancelled.get()) : ProjectPackage::prepare(file, directory.getParentDirectory(), work->package, cancelled.get());
        if (result.failed()) work->error = result.getErrorMessage();
        else {
          const auto state = ProjectPackage::resolveEngineState(work->package.document["engine"],
              work->package.document["sampleAssetId"].toString(), work->package.stagingDirectory);
          work->sample = AudioEngine::prepareSampleState(state);
          work->error = work->sample.error;
          if (work->error.isEmpty())
            work->sequence = AudioEngine::prepareSequenceState(state, packageResolver(work->package.stagingDirectory), work->error, cache);
          if (work->error.isEmpty()) {
            work->previousSample = AudioEngine::prepareSampleState(previous);
            work->error = work->previousSample.error;
          }
          if (work->error.isEmpty())
            work->previousSequence = AudioEngine::prepareSequenceState(previous, packageResolver(directory), work->error, cache);
        }
      } else {
        const auto result = portable ? ProjectFormatV2::write(file, directory, document, nativeProjectPluginAccess(cancelled), cancelled.get()) : ProjectPackage::write(file, directory, document, cancelled.get());
        if (result.failed()) work->error = result.getErrorMessage();
      }
    } catch (...) {
      work->error = juce::String::fromUTF8("프로젝트 파일을 처리할 자원이 부족하거나 오류가 발생했습니다.");
    }
    juce::MessageManager::callAsync([this, active, cancelled, opening, work, sourceRevision] {
      if (!active->load())
        return;
      if (cancelled->load() && work->error.isEmpty())
        work->error = juce::String::fromUTF8("프로젝트 파일 작업을 취소했습니다.");
      if (work->error.isNotEmpty()) {
        packageBusy = false;
        projectFilesStatus = object({{"status", "failed"}, {"action", opening ? "open" : "save"},
                                      {"message", work->error}, {"rollback", "restored"}});
      } else if (opening)
        finishProjectPackageOpen(work);
      else {
        packageBusy = false;
        projectFilesStatus = object({{"status", "succeeded"}, {"action", "save"},
                                      {"fileName", work->fileName}, {"sourceRevision", sourceRevision}, {"backupName", ""}});
      }
    });
  });
}

void BridgeSession::finishProjectPackageOpen(std::shared_ptr<ProjectPackageWork> work) {
  const auto previous = engine->persistentState();
  const auto previousHistory = history;
  const auto previousProvenance = projectProvenance;
  const auto previousRevision = revision;
  const auto previousProjectId = projectId;
  const auto previousWritable = storageWritable;
  const auto wasPlaying = engine->isPlaying();
  AudioEngine::ScopedBatchEdit batch(*engine);
  auto imported = work->package.document.clone();
  const auto nextProjectId = "bridge-" + juce::Uuid().toString();
  const auto target = ProjectPackage::resolveEngineState(imported["engine"], imported["sampleAssetId"].toString(), directory);
  auto importedHistory = imported["history"].clone();
  for (const auto &key : {"undo", "redo"})
    for (auto &checkpoint : *importedHistory[key].getArray())
      checkpoint = ProjectPackage::resolveEngineState(checkpoint, checkpoint["sampleAssetId"].toString(), directory);
  ProjectHistory nextHistory;
  juce::String error;
  const auto supportedState = engine->persistentState();
  const auto supports = [&supportedState](const juce::var &state) {
    for (const auto &field : state.getDynamicObject()->getProperties())
      if (!supportedState.hasProperty(field.name)) return false;
    return true;
  };
  if (!supports(target))
    error = juce::String::fromUTF8("백업의 기능을 현재 브리지가 지원하지 않아 열지 않았습니다. 원본은 보존됩니다.");
  for (const auto &key : {"undo", "redo"})
    for (const auto &checkpoint : *importedHistory[key].getArray())
      if (!supports(checkpoint))
        error = juce::String::fromUTF8("백업 이력의 기능을 현재 브리지가 지원하지 않습니다.");
  if (!nextHistory.restore(importedHistory) || revision == 9007199254740991LL)
    error = juce::String::fromUTF8("복구할 이력이나 현재 리비전을 확인해 주세요.");
  juce::Array<juce::var> commands;
  for (const auto &[id, result] : results)
    commands.add(object({{"body", commandBodies.at(id)}, {"result", result}}));
  auto *fields = imported.getDynamicObject();
  fields->setProperty("revision", revision + 1);
  fields->setProperty("projectId", nextProjectId);
  fields->setProperty("commands", commands);
  if (error.isEmpty()) {
    const auto saved = saveDocument(work->package.stagingDirectory.getChildFile("project.json"), imported);
    if (saved.failed()) error = saved.getErrorMessage();
    if (error.isEmpty()) {
      const auto pairingSaved = saveDocument(work->package.stagingDirectory.getChildFile("pairing.json"),
          object({{"code", pairingCode}, {"origin", origin}, {"port", 45821}}));
      if (pairingSaved.failed())
        error = juce::String::fromUTF8("현재 브리지 연결 정보를 유지하지 못해 열기를 중단했습니다.");
    }
  }
  juce::File backup;
  if (error.isEmpty()) {
    assets.clearUploads();
    const auto installed = ProjectPackage::install(directory, work->package, backup);
    if (installed.failed()) error = installed.getErrorMessage();
    else {
      work->installed = true;
      assets.invalidateMetadata();
      engine->setPlaying(false);
      work->sample.file = target["samplePath"].toString().isEmpty() ? juce::File() : juce::File(target["samplePath"].toString());
      try {
        error = engine->restorePreparedState(target, std::move(work->sample), std::move(work->sequence));
      } catch (...) {
        error = juce::String::fromUTF8("프로젝트 적용 중 오류가 발생했습니다.");
      }
      if (error.isEmpty()) {
        history = std::move(nextHistory);
        projectProvenance = imported.hasProperty("projectProvenance") ? imported["projectProvenance"] : emptyProjectProvenance();
        revision = previousRevision + 1;
        projectId = nextProjectId;
        storageWritable = true;
        if (!persist()) error = juce::String::fromUTF8("복구한 프로젝트 저장에 실패했습니다.");
      }
    }
  }
  bool rollbackVerified = true;
  if (error.isNotEmpty() && work->installed) {
    const auto restoredDirectory = ProjectPackage::rollback(directory, backup);
    assets.invalidateMetadata();
    work->previousSample.file = previous["samplePath"].toString().isEmpty() ? juce::File() : juce::File(previous["samplePath"].toString());
    juce::String restoredEngine;
    try {
      restoredEngine = engine->restorePreparedState(previous, std::move(work->previousSample), std::move(work->previousSequence));
    } catch (...) {
      restoredEngine = juce::String::fromUTF8("이전 엔진 복원에 실패했습니다.");
    }
    history = previousHistory;
    projectProvenance = previousProvenance;
    revision = previousRevision;
    projectId = previousProjectId;
    storageWritable = previousWritable;
    rollbackVerified = restoredDirectory.wasOk() && restoredEngine.isEmpty();
    if (!rollbackVerified) {
      storageWritable = false;
      engine->setPlaying(false);
      error += juce::String::fromUTF8(" 이전 상태 복원을 확인하지 못해 편집을 중단했습니다. 백업 폴더를 보존했습니다.");
    } else engine->setPlaying(wasPlaying);
  }
  packageBusy = false;
  if (error.isNotEmpty()) {
    projectFilesStatus = object({{"status", "failed"}, {"action", "open"}, {"message", error},
                                  {"rollback", rollbackVerified ? "restored" : "unverified"}});
    lastError = error;
  } else {
    lastError.clear();
    projectFilesStatus = object({{"status", "succeeded"}, {"action", "open"}, {"fileName", work->fileName},
                                  {"sourceRevision", revision}, {"backupName", backup.getFileName()}});
  }
}
} // namespace ayotbi
