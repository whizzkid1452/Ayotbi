#include "RenderJob.h"
#include "project/MissingPlugins.h"
#include "plugin_probe/ChildRunner.h"
#include "project/ProjectJson.h"
#include "storage/FileIO.h"
#include <juce_cryptography/juce_cryptography.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <set>

namespace ayotbi::render {
namespace {
namespace fs = std::filesystem;
using Json = nlohmann::json;
fs::path path(const juce::File& file) { return fs::u8path(file.getFullPathName().toStdString()); }
void require(bool valid, const std::string& message) { if (!valid) throw std::runtime_error(message); }
template <typename T> T stored(storage::StoreResult<T> result)
{
    if (const auto* error = std::get_if<storage::StoreError>(&result)) throw std::runtime_error(error->code + ": " + error->message);
    return std::get<T>(std::move(result));
}
void writeJson(const juce::File& file, const Json& value)
{
    storage::detail::atomicWrite(path(file.getParentDirectory()), path(file), value.dump(2));
}
Json readJson(const juce::File& file)
{
    return project::detail::parseCheckedJson(storage::detail::readText(path(file), 8 * 1024 * 1024));
}

#if JUCE_WINDOWS
juce::String progressLockName(const juce::File& folder)
{
    return "AyotbiRenderProgress-" + folder.getFileName();
}
#endif

std::optional<float> readRenderProgress(const juce::File& folder)
{
#if JUCE_WINDOWS
    juce::InterProcessLock lock(progressLockName(folder));
    if (!lock.enter(0)) return {};
#endif

    const auto file = folder.getChildFile("progress.json");
    if (!file.existsAsFile()) return {};

    const auto value = readJson(file).at("progress").get<float>();
    require(std::isfinite(value) && value >= 0 && value <= 1, "렌더 진행률이 유효하지 않습니다.");
    return value;
}

bool hexDigest(const Json& value, std::size_t digits)
{
    if (!value.is_string()) return false;

    const auto& text = value.get_ref<const std::string&>();
    return text.size() == digits && std::all_of(text.begin(), text.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}

std::set<project::Id> verifyProvenance(const Json& manifest, const project::Project& project)
{
    const auto& plugins = manifest.at("plugins");
    require(plugins.is_array() && plugins.size() == project.plugins.size(), "렌더 플러그인 목록이 원본과 다릅니다.");
    std::set<project::Id> ids, missing;
    for (const auto& entry : plugins) {
        const auto id = entry.at("id").get<project::Id>();
        const auto found = project.plugins.find(id);
        require(found != project.plugins.end() && ids.insert(id).second, "렌더 플러그인 ID가 원본과 다릅니다.");
        const auto& plugin = found->second;
        const bool unavailable = entry.value("unavailable", false);
        if (unavailable) {
            require(manifest.at("version") == independentStemPackageVersion && entry.at("version").is_null(), "누락 장치 기록이 유효하지 않습니다.");
            missing.insert(id);
        }
        const Json expectedState = plugin.stateHash ? Json(*plugin.stateHash) : Json(nullptr);
        require((unavailable || (plugin.stateHash.has_value() && entry.at("version").is_string()))
            && entry.at("identity") == plugin.identifier && entry.at("stateHash") == expectedState && entry.at("bypassed") == plugin.bypassed,
            "렌더 플러그인 상태가 원본과 다릅니다.");
    }

    const auto& environment = manifest.at("environment");
    for (const auto* name : { "appVersion", "os" })
        require(environment.at(name).is_string() && !environment.at(name).get_ref<const std::string&>().empty(),
            "렌더 환경 정보가 유효하지 않습니다.");
    require(hexDigest(environment.at("juce"), 40) && hexDigest(environment.at("tracktion"), 40)
        && hexDigest(environment.at("patch"), 64) && environment.at("cpu").is_string()
        && environment.at("pointerBits").is_number_integer()
        && (environment.at("pointerBits") == 32 || environment.at("pointerBits") == 64),
        "렌더 엔진 버전 정보가 유효하지 않습니다.");
    return missing;
}
}

std::string canonicalProject(const project::Project& model)
{
    auto result = project::writeProjectJson(model);
    require(std::holds_alternative<std::string>(result), "렌더 원본 프로젝트가 유효하지 않습니다.");
    return std::get<std::string>(std::move(result));
}
std::string textHash(const std::string& text) { return juce::SHA256(text.data(), text.size()).toHexString().toStdString(); }

namespace {

std::string_view formatExtension(project::RenderFormat format)
{
    switch (format) {
    case project::RenderFormat::wav: return "wav";
    case project::RenderFormat::aiff: return "aiff";
    case project::RenderFormat::flac: return "flac";
    }
    throw std::invalid_argument("Unsupported audio format");
}

}

std::string outputFileName(const project::RenderSettings& settings, std::size_t output)
{
    if (settings.mixingStems) {
        const std::array names { "dry-", "processed-", "return-" };
        const auto& stem = *settings.mixingStems;
        const auto& trackId = output == 2 ? stem.returnBusId : stem.sourceTrackId;
        return names.at(output) + trackId + "." + std::string(formatExtension(settings.format));
    }

    const auto track = settings.trackForOutput(output);
    auto name = track ? "stem-" + *track : "mix";
    name += '.';
    name += formatExtension(settings.format);
    return name;
}

juce::File VerifiedRender::listeningFile() const
{
    return folder.getChildFile(outputFileName(plan.settings, plan.settings.mixingStems ? 1 : 0));
}

std::unique_ptr<juce::AudioFormat> outputFormat(project::RenderFormat format)
{
    switch (format) {
    case project::RenderFormat::wav: return std::make_unique<juce::WavAudioFormat>();
    case project::RenderFormat::aiff: return std::make_unique<juce::AiffAudioFormat>();
    case project::RenderFormat::flac: return std::make_unique<juce::FlacAudioFormat>();
    }
    throw std::invalid_argument("Unsupported audio format");
}

nlohmann::json settingsJson(const project::RenderSettings& value)
{
    Json result { { "beginSeconds", value.beginSeconds }, { "endSeconds", value.endSeconds }, { "sampleRateHz", value.sampleRateHz },
        { "bitDepth", value.bitDepth }, { "channels", value.channels }, { "blockSize", value.blockSize },
        { "timeoutSeconds", value.timeoutSeconds }, { "stems", value.stems } };
    if (value.tailSeconds > 0) result["tailSeconds"] = value.tailSeconds;
    if (value.normalisePeak) result["normalisePeak"] = true;
    if (value.dither) result["dither"] = true;
    if (!value.includeMix) result["includeMix"] = false;
    if (value.format != project::RenderFormat::wav) result["format"] = formatExtension(value.format);
    if (value.mixingStems) {
        result["mixingStems"] = { { "sourceTrackId", value.mixingStems->sourceTrackId },
            { "returnBusId", value.mixingStems->returnBusId } };
    }
    return result;
}
project::RenderSettings readSettings(const Json& json)
{
    project::RenderSettings value;
    value.beginSeconds = json.at("beginSeconds").get<double>(); value.endSeconds = json.at("endSeconds").get<double>();
    value.sampleRateHz = json.at("sampleRateHz").get<int>(); value.bitDepth = json.at("bitDepth").get<int>();
    value.channels = json.at("channels").get<int>(); value.blockSize = json.at("blockSize").get<int>();
    value.timeoutSeconds = json.at("timeoutSeconds").get<int>(); value.stems = json.at("stems").get<std::vector<std::string>>();
    value.includeMix = json.value("includeMix", true);
    value.tailSeconds = json.value("tailSeconds", 0.0);
    value.normalisePeak = json.value("normalisePeak", false);
    value.dither = json.value("dither", false);
    const auto format = json.value("format", std::string("wav"));
    if (format == "aiff") value.format = project::RenderFormat::aiff;
    else if (format == "flac") value.format = project::RenderFormat::flac;
    else require(format == "wav", "내보내기 포맷이 유효하지 않습니다.");
    if (json.contains("mixingStems")) {
        const auto& stems = json.at("mixingStems");
        value.mixingStems = project::MixingStems { stems.at("sourceTrackId").get<project::Id>(),
            stems.at("returnBusId").get<project::Id>() };
    }

    return value;
}

Json inspectAudio(const juce::File& file, const project::RenderPlan& plan, const std::function<bool()>& cancelled)
{
    storage::detail::requireRegularFile(path(file));
    require(file.getSize() > 0 && file.getSize() < 0xffffffffLL, "렌더 파일 크기가 유효하지 않습니다.");
    const auto& settings = plan.settings;
    auto format = outputFormat(settings.format);
    auto input = file.createInputStream();
    require(input != nullptr, "렌더 오디오를 열지 못했습니다.");
    std::unique_ptr<juce::AudioFormatReader> reader(format->createReaderFor(input.release(), true));
    require(reader && reader->sampleRate == settings.sampleRateHz && reader->numChannels == static_cast<unsigned>(settings.channels)
        && reader->bitsPerSample == static_cast<unsigned>(settings.bitDepth) && reader->lengthInSamples == plan.frames
        && reader->usesFloatingPointData == (settings.bitDepth == 32), "렌더 오디오의 길이·채널·포맷이 요청과 다릅니다.");
    juce::AudioBuffer<float> block(settings.channels, 8192); double peak = 0;
    for (std::int64_t start = 0; start < plan.frames; start += block.getNumSamples()) {
        require(!cancelled || !cancelled(), "렌더 검증을 취소했습니다.");
        const int count = static_cast<int>(std::min<std::int64_t>(block.getNumSamples(), plan.frames - start));
        require(reader->read(&block, 0, count, start, true, true), "렌더 오디오를 끝까지 읽지 못했습니다.");
        for (int channel = 0; channel < settings.channels; ++channel) for (int sample = 0; sample < count; ++sample) {
            const double value = block.getSample(channel, sample);
            require(std::isfinite(value), "렌더 오디오에 유효하지 않은 샘플이 있습니다."); peak = std::max(peak, std::abs(value));
        }
    }
    auto stream = file.createInputStream(); require(stream != nullptr, "렌더 파일 해시를 읽지 못했습니다.");
    return { { "file", file.getFileName().toStdString() }, { "sha256", juce::SHA256(*stream).toHexString().toStdString() },
        { "frames", plan.frames }, { "bytes", file.getSize() }, { "peak", peak } };
}

VerifiedRender verifyPackage(const juce::File& folder, const std::function<bool()>& cancelled)
{
    storage::detail::rejectSymlink(path(folder));
    const auto manifest = readJson(folder.getChildFile("render.json"));
    const auto& version = manifest.at("version");
    require(version.is_number_integer() && (version == 1 || version == wavRenderPackageVersion || version == multiFormatRenderPackageVersion
        || version == mixingStemsRenderPackageVersion || version == independentStemPackageVersion)
        && manifest.at("complete") == true, "완성된 렌더 패키지가 아닙니다.");

    const auto sourceBytes = storage::detail::readText(path(folder.getChildFile("source.json")));
    auto source = project::readProjectJson(sourceBytes);
    require(std::holds_alternative<project::Project>(source), "렌더 원본 문서가 유효하지 않습니다.");
    VerifiedRender result;
    result.source = std::get<project::Project>(std::move(source));
    result.folder = folder;
    result.sourceHash = textHash(sourceBytes);
    require(manifest.at("sourceHash") == result.sourceHash && sourceBytes == canonicalProject(result.source),
        "렌더와 원본 프로젝트의 해시가 다릅니다.");
    if (version != 1) {
        const auto& documentHash = manifest.at("sourceDocumentHash");
        require(hexDigest(documentHash, 64), "렌더에 사용한 저장 파일의 해시가 유효하지 않습니다.");
        result.sourceDocumentHash = documentHash.get<std::string>();
    }

    const auto missing = verifyProvenance(manifest, result.source);
    const auto planned = project::planRender(result.source, readSettings(manifest.at("settings")));
    require(std::holds_alternative<project::RenderPlan>(planned), "렌더 설정이 유효하지 않습니다.");
    result.plan = std::get<project::RenderPlan>(planned);
    const bool extended = !result.plan.settings.includeMix || !missing.empty();
    require(extended == (version == independentStemPackageVersion), "패키지의 장치 가용성 정보가 버전과 다릅니다.");
    require(extended || result.plan.settings.mixingStems.has_value() == (version == mixingStemsRenderPackageVersion),
        "패키지 버전과 믹싱 전달용 스템 설정이 다릅니다.");
    require(result.plan.settings.format == project::RenderFormat::wav || version == multiFormatRenderPackageVersion
        || version == mixingStemsRenderPackageVersion || version == independentStemPackageVersion,
        "이 렌더 패키지 버전은 WAV만 지원합니다.");
    require(manifest.at("settings") == settingsJson(result.plan.settings), "렌더 설정이 샘플 단위로 정규화되지 않았습니다.");

    require(result.plan.settings.includeMix || version == independentStemPackageVersion, "이 버전에서는 스템 단독 패키지를 지원하지 않습니다.");
    const auto& outputs = manifest.at("outputs");
    require(outputs.is_array() && outputs.size() == result.plan.settings.outputCount(), "렌더 파일 목록이 다릅니다.");
    const auto listeningIndex = result.plan.settings.mixingStems ? std::size_t { 1 } : std::size_t { 0 };
    for (std::size_t index = 0; index < outputs.size(); ++index) {
        const auto& settings = result.plan.settings;
        const auto target = settings.trackForOutput(index);
        const auto dependencies = settings.mixingStems ? project::missingMixingStemInputs(result.source, missing, *target)
            : project::missingRenderInputs(result.source, missing, target);
        require(dependencies.empty(),
            "출력에 필요한 VST3가 누락 장치로 기록됐습니다.");
        const auto name = outputFileName(settings, index);
        require(outputs[index].at("file") == name, "렌더 파일 이름이 유효하지 않습니다.");
        const auto actual = inspectAudio(folder.getChildFile(name), result.plan, cancelled);
        require(actual == outputs[index], "렌더 파일이 기록된 해시·크기·피크와 다릅니다.");
        if (index == listeningIndex) result.listeningHash = actual.at("sha256").get<std::string>();
    }
    return result;
}

storage::StoreResult<std::string> importForListening(const VerifiedRender& verified, storage::ProjectStore& store,
    const std::function<bool()>& cancelled)
{
    const auto source = verified.listeningFile();
    const auto& settings = verified.plan.settings;
    try {
        if (settings.format == project::RenderFormat::wav) {
            auto imported = store.importContent(storage::ContentKind::audio, path(source), cancelled);
            if (const auto* hash = std::get_if<std::string>(&imported); hash && *hash != verified.listeningHash)
                return storage::StoreError { "render_changed", "검증 후 렌더 파일이 변경되었습니다.", {} };

            return imported;
        }

        auto input = source.createInputStream();
        require(input && juce::SHA256(*input).toHexString().toStdString() == verified.listeningHash && input->setPosition(0),
            "검증 후 렌더 파일이 변경되었습니다.");
        auto format = outputFormat(settings.format);
        std::unique_ptr<juce::AudioFormatReader> reader(format->createReaderFor(input.release(), true));
        require(reader && reader->lengthInSamples == verified.plan.frames && reader->sampleRate == settings.sampleRateHz
            && reader->numChannels == static_cast<unsigned>(settings.channels) && reader->bitsPerSample == static_cast<unsigned>(settings.bitDepth),
            "청취용 렌더 파일의 오디오 정보가 달라졌습니다.");

        juce::TemporaryFile decoded(".wav");
        auto stream = decoded.getFile().createOutputStream();
        require(stream != nullptr, "청취용 WAV 파일을 만들지 못했습니다.");
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(stream.release(), reader->sampleRate,
            reader->numChannels, settings.bitDepth, {}, 0));
        require(writer != nullptr, "청취용 WAV 인코더를 만들지 못했습니다.");
        for (std::int64_t frame = 0; frame < reader->lengthInSamples;) {
            require(!cancelled || !cancelled(), "청취용 변환을 취소했습니다.");
            const auto count = std::min<std::int64_t>(16384, reader->lengthInSamples - frame);
            require(writer->writeFromAudioReader(*reader, frame, count), "청취용 PCM을 끝까지 기록하지 못했습니다.");
            frame += count;
        }
        writer.reset();

        return store.importContent(storage::ContentKind::audio, path(decoded.getFile()), cancelled);
    } catch (const std::exception& error) {
        return storage::StoreError { "render_listening", error.what(), {} };
    }
}

project::Project playbackModel(const VerifiedRender& verified, const std::string& assetHash)
{
    project::Project playback; playback.id = verified.source.id; playback.name = verified.source.name;
    playback.sampleRateHz = verified.plan.settings.sampleRateHz;
    playback.tracks.emplace("render-mix", project::Track { "렌더 청취" }); playback.trackOrder = { "render-mix" };
    playback.routes.emplace("render-output", project::Route { "render-mix" });
    playback.assets.emplace(assetHash, project::AudioAsset { playback.sampleRateHz, verified.plan.settings.channels, { verified.plan.frames } });
    playback.audioClips.emplace("render-clip", project::AudioClip { "render-mix", assetHash, {}, {}, { verified.plan.frames } });
    return playback;
}

juce::File companionRenderer()
{
    const auto executable = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
#if JUCE_MAC
    const auto packaged = executable.getParentDirectory().getChildFile("Helpers/Ayotbi Render Worker.app/Contents/MacOS/Ayotbi Render Worker");
    const auto configuration = executable.getParentDirectory().getParentDirectory().getParentDirectory();
    const auto development = configuration.getParentDirectory().getParentDirectory().getChildFile("AyotbiRenderWorker_artefacts")
        .getChildFile(configuration.getFileName()).getChildFile("Ayotbi Render Worker.app/Contents/MacOS/Ayotbi Render Worker");
#else
    const auto packaged = executable.getChildFile("Ayotbi Render Worker.exe");
    const auto development = executable.getParentDirectory().getParentDirectory().getChildFile("AyotbiRenderWorker_artefacts")
        .getChildFile(executable.getFileName()).getChildFile("Ayotbi Render Worker.exe");
#endif
    return packaged.existsAsFile() ? packaged : development;
}

void writeRenderProgress(const juce::File& folder, double value)
{
#if JUCE_WINDOWS
    // Windows requires the previous progress file to be closed before replacement.
    juce::InterProcessLock lock(progressLockName(folder));
    const juce::InterProcessLock::ScopedLockType guard(lock);
    require(guard.isLocked(), "렌더 진행 상태를 잠그지 못했습니다.");
#endif
    writeJson(folder.getChildFile("progress.json"), { { "progress", value } });
}

storage::StoreResult<VerifiedRender> exportProject(const juce::File& projectFolder, const std::string& expectedDocumentHash,
    const engine::PluginRegistry& registry, const project::RenderSettings& settings, const juce::File& destinationParent,
    const std::function<bool()>& cancelled, std::atomic<float>& progress)
{
    juce::File stage; bool safeToClean = true;
    try {
        require(!cancelled || !cancelled(), "렌더를 취소했습니다.");
        storage::ProjectStore store(path(projectFolder)); const auto loaded = stored(store.load());
        require(loaded.documentHash == expectedDocumentHash, "저장 파일이 변경되었습니다. 다시 열거나 저장한 뒤 렌더해주세요.");
        const auto planned = project::planRender(loaded.project, settings);
        if (const auto* issues = std::get_if<project::ValidationIssues>(&planned)) return storage::StoreError { "render_settings", issues->front().message, *issues };
        const auto plan = std::get<project::RenderPlan>(planned);
        const auto helper = companionRenderer(); require(helper.existsAsFile(), "렌더 도구를 찾지 못했습니다. 앱과 함께 설치해주세요.");
        require(destinationParent.isDirectory(), "출력 부모 폴더가 없습니다."); storage::detail::rejectSymlink(path(destinationParent));
        require(fs::space(path(destinationParent)).available > plan.estimatedBytes + 256ULL * 1024 * 1024, "렌더할 여유 공간이 부족합니다.");
        const auto id = juce::Uuid().toString(); stage = destinationParent.getChildFile(".ayotbi-render-partial-" + id);
        require(fs::create_directory(path(stage)), "렌더 준비 폴더가 이미 존재합니다.");
        Json descriptions = Json::array();
        for (const auto& [identity, description] : registry) descriptions.push_back({ { "identity", identity }, { "xml", description.createXml()->toString().toStdString() } });
        writeJson(stage.getChildFile("job.json"), { { "version", 1 }, { "projectFolder", projectFolder.getFullPathName().toStdString() },
            { "documentHash", expectedDocumentHash }, { "sourceHash", textHash(canonicalProject(loaded.project)) },
            { "settings", settingsJson(plan.settings) }, { "plugins", descriptions } });
        std::string progressError;
        const auto child = plugins::runChildProcess({ helper.getFullPathName(), "--job", stage.getFullPathName() }, settings.timeoutSeconds * 1000,
            cancelled, [&] {
                try {
                    if (const auto value = readRenderProgress(stage)) progress.store(*value);
                } catch (const std::exception& error) {
                    progressError = error.what();
                    throw;
                }
            });
        safeToClean = !child.started || child.stopped;
        require(safeToClean, "렌더 도구를 종료하지 못했습니다. 준비 폴더를 보존했습니다: " + stage.getFullPathName().toStdString());
        require(child.started, "렌더 도구를 실행하지 못했습니다.");
        require(!child.cancelled && (!cancelled || !cancelled()), "렌더를 취소했습니다.");
        require(!child.timedOut, "설정한 렌더 제한 시간을 초과했습니다.");
        require(!child.controlFailed, "렌더 진행 상태를 읽지 못했습니다. " + progressError);
        if (child.exitCode != 0 || child.signal != 0) {
            const auto report = stage.getChildFile("error.json");
            throw std::runtime_error(report.existsAsFile() ? readJson(report).at("error").get<std::string>() : "렌더 도구가 비정상 종료되었습니다.");
        }
        auto result = verifyPackage(stage, cancelled);
        require(result.sourceHash == textHash(canonicalProject(loaded.project))
            && result.sourceDocumentHash == expectedDocumentHash && result.plan.settings == plan.settings,
            "요청과 다른 렌더 결과입니다.");
        storage::detail::removeFile(path(stage.getChildFile("job.json")));
        if (stage.getChildFile("progress.json").existsAsFile()) storage::detail::removeFile(path(stage.getChildFile("progress.json")));
        require(!cancelled || !cancelled(), "렌더 게시를 취소했습니다.");
        const auto output = destinationParent.getChildFile("Ayotbi-render-" + id);
        require(!output.exists(), "렌더 출력 폴더가 이미 존재합니다."); fs::rename(path(stage), path(output));
        storage::detail::syncDirectory(path(destinationParent)); result.folder = output; progress.store(1); return result;
    } catch (const std::exception& error) {
        if (safeToClean && stage.isDirectory()) stage.deleteRecursively();
        return storage::StoreError { "render_failed", error.what(), {} };
    }
}

}
