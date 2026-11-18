#include "SamplePreview.h"
#include "AudioImport.h"
#include "project/AudioClipEdit.h"
#include "render/RenderJob.h"
#include "storage/JuceFilePath.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <iterator>

namespace ayotbi::desktop {

SamplePreviewTransform samplePreviewTransform(const SampleMetadata& sample, const project::Project& project, double position)
{
    SamplePreviewTransform transform;
    if (sample.bpm && !project.tempoMap.empty()) {
        const auto tick = project::ticksAtSeconds(project, position).value_or(project::Ticks {});
        const auto next = std::ranges::upper_bound(project.tempoMap, tick, {}, &project::TempoPoint::position);
        transform.projectBpm = next == project.tempoMap.begin() ? next->bpm : std::prev(next)->bpm;
        if (std::abs(transform.projectBpm - *sample.bpm) > 1e-6) transform.sourceBpm = sample.bpm;
    }

    if (sample.key && project.musicalKey) {
        int root = project.musicalKey->root;
        // Relative major and natural minor share the same pitch collection.
        if (sample.key->scale == project::Scale::major && project.musicalKey->scale == project::Scale::naturalMinor)
            root = (root + 3) % 12;
        else if (sample.key->scale == project::Scale::naturalMinor && project.musicalKey->scale == project::Scale::major)
            root = (root + 9) % 12;

        transform.transpose = (root - sample.key->root + 18) % 12 - 6;
    }
    return transform;
}

storage::StoreResult<std::shared_ptr<juce::TemporaryFile>> prepareSamplePreview(
    const juce::File& file, const SamplePreviewTransform& transform, const std::function<bool()>& cancelled)
{
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("ayotbi-sample-preview-" + juce::Uuid().toString());
    if (const auto result = dir.createDirectory(); result.failed())
        return storage::StoreError { "preview_io", result.getErrorMessage().toStdString(), {} };

    struct ScratchFolder {
        juce::File folder;
        ~ScratchFolder() { folder.deleteRecursively(); }
    } scratch { dir };

    const auto sourceFolder = dir.getChildFile("source");
    storage::ProjectStore store(storage::filePath(sourceFolder));
    const auto imported = importAudio(file, dir, store, cancelled);
    if (const auto* error = std::get_if<storage::StoreError>(&imported)) return *error;

    const auto& audio = std::get<ImportedAudio>(imported);
    project::Project model;
    model.id = "sample-preview";
    model.name = audio.name;
    model.schemaVersion = project::audioSampleProjectSchema;
    model.tempoMap.front().bpm = transform.projectBpm;
    model.assets.emplace(audio.hash, audio.asset);
    model.trackOrder = { "sample-track" };
    project::Track track;
    track.name = audio.name;
    model.tracks.emplace("sample-track", std::move(track));
    model.routes.emplace("sample-output", project::Route { "sample-track", {}, project::RouteKind::output });
    const auto& clip = model.audioClips.emplace("sample-clip", project::AudioClip { "sample-track", audio.hash, {}, {},
        audio.asset.length, {}, {}, 0.0, transform.sourceBpm, transform.transpose }).first->second;

    project::RenderSettings settings;
    settings.endSeconds = project::audioClipSecondsAtSample(model, clip, clip.sourceLength.value);
    settings.channels = audio.asset.channels;
    settings.bitDepth = 32;
    if (audio.asset.sampleRateHz == 44100 || audio.asset.sampleRateHz == 96000) settings.sampleRateHz = audio.asset.sampleRateHz;
    const project::ProjectSnapshot snapshot { std::make_shared<const project::Project>(std::move(model)), "preview", 0 };
    const auto saved = store.save(snapshot, {});
    if (const auto* error = std::get_if<storage::StoreError>(&saved)) return *error;

    std::atomic<float> progress { 0 };
    const auto rendered = render::exportProject(sourceFolder, std::get<storage::SaveResult>(saved).documentHash,
        {}, settings, dir, cancelled, progress);
    if (const auto* error = std::get_if<storage::StoreError>(&rendered)) return *error;

    const auto& package = std::get<render::VerifiedRender>(rendered);
    auto preview = std::make_shared<juce::TemporaryFile>(juce::String(".wav"));
    if (!package.folder.getChildFile("mix.wav").moveFileTo(preview->getFile()))
        return storage::StoreError { "preview_io", "변환한 미리 듣기 WAV를 열 수 없습니다.", {} };

    return preview;
}

}
