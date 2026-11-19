#include "storage/PluginPreset.h"
#include "storage/ProjectStore.h"
#include "storage/RecoveryStore.h"

#include <fstream>
#include <iostream>
#include <stdexcept>
#include <random>
#ifndef _WIN32
#include <sys/wait.h>
#include <sys/resource.h>
#include <csignal>
#include <unistd.h>
#endif

using namespace ayotbi::storage;
using namespace ayotbi::project;
namespace fs = std::filesystem;
namespace {
int checks = 0;
void require(bool condition, const std::string& message)
{
    ++checks;
    if (!condition) throw std::runtime_error(message);
}
template <typename T>
T success(StoreResult<T> result)
{
    if (const auto* error = std::get_if<StoreError>(&result)) throw std::runtime_error(error->code + ": " + error->message);
    ++checks;
    return std::get<T>(std::move(result));
}
template <typename T>
void expectError(const StoreResult<T>& result, const std::string& code)
{
    const auto* error = std::get_if<StoreError>(&result);
    require(error && error->code == code, "Expected " + code + (error ? ", received " + error->code : ", received success"));
}
struct TempDirectory {
    fs::path path = fs::temp_directory_path() / ("ayotbi-storage-" + std::to_string(std::random_device {}()) + "-한글");
    TempDirectory() { fs::create_directory(path); }
    ~TempDirectory() { std::error_code ignored; fs::remove_all(path, ignored); }
};
void write(const fs::path& file, const std::string& text)
{
    std::ofstream out(file, std::ios::binary); out.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!out) throw std::runtime_error("Test fixture write failed");
}
std::string read(const fs::path& file)
{
    std::ifstream input(file, std::ios::binary);
    return { std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>() };
}
ProjectSnapshot snapshot(std::string name, Revision revision = 0)
{
    Project project; project.id = "song"; project.name = std::move(name);
    return { std::make_shared<const Project>(std::move(project)), "activation-a", revision };
}
std::string wav()
{
    std::string bytes;
    auto integer = [&](unsigned value, unsigned count) { for (unsigned i = 0; i < count; ++i) bytes += static_cast<char>((value >> (8 * i)) & 255); };
    bytes += "RIFF"; integer(40, 4); bytes += "WAVEfmt "; integer(16, 4); integer(1, 2); integer(1, 2);
    integer(48000, 4); integer(96000, 4); integer(2, 2); integer(16, 2); bytes += "data"; integer(4, 4); integer(0, 4);
    return bytes;
}
void testContentAndSave()
{
    TempDirectory temp;
    ProjectStore store(temp.path / "프로젝트");
    const auto source = temp.path / "input.wav";
    const auto plugin = temp.path / "state.bin";
    write(source, wav()); write(plugin, "abc");
    const auto audioHash = success(store.importContent(ContentKind::audio, source));
    const auto pluginHash = success(store.importContent(ContentKind::pluginState, plugin));
    require(pluginHash == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "SHA-256 known vector abc");
    write(plugin, "");
    require(success(store.importContent(ContentKind::pluginState, plugin)) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", "SHA-256 empty vector");
    write(plugin, std::string(1000000, 'a'));
    require(success(store.importContent(ContentKind::pluginState, plugin)) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0", "SHA-256 million-byte streaming vector");
    require(success(store.importContent(ContentKind::audio, source)) == audioHash, "Import deduplicates identical bytes");
    require(read(store.contentPath(ContentKind::audio, audioHash)) == wav(), "Imported bytes are exact");
    auto project = *snapshot("테스트 곡").project;
    project.assets.emplace(audioHash, AudioAsset { 48000, 1, { 2 } });
    project.tracks.emplace("audio", Track { "보컬", TrackKind::audio, 0, 0, false, false, { "fx" } });
    project.trackOrder = { "audio" };
    project.routes.emplace("out", Route { "audio" });
    project.plugins.emplace("fx", Plugin { PluginFormat::vst3, "test.plugin", pluginHash, {} });
    project.audioClips.emplace("clip", AudioClip { "audio", audioHash, { 0 }, { 0 }, { 2 } });
    ProjectSnapshot full { std::make_shared<const Project>(project), "activation-a", 42 };
    const auto saved = success(store.save(full, std::nullopt));
    const auto document = temp.path / "프로젝트" / "project.json";
    const auto originalBytes = read(document);
    const auto loaded = success(store.load());
    require(loaded.project == project && loaded.documentHash == saved.documentHash && !loaded.recovered, "Complete snapshot loads exactly");
    require(success(store.save(full, saved.documentHash)).documentHash == saved.documentHash && read(document) == originalBytes, "Repeated save is byte-identical");
    expectError(store.save(snapshot("new"), std::nullopt), "stale_document");
    require(read(document) == originalBytes, "Stale save preserves document");
    write(store.contentPath(ContentKind::audio, audioHash), "broken");
    expectError(store.load(), "content_hash_mismatch");
    expectError(store.importContent(ContentKind::audio, source), "content_hash_mismatch");
    require(read(store.contentPath(ContentKind::audio, audioHash)) == "broken", "Corrupt immutable content is not silently replaced");
    fs::remove(store.contentPath(ContentKind::audio, audioHash));
    expectError(store.load(), "missing_content");
    expectError(store.save(full, saved.documentHash), "missing_content");
    require(read(document) == originalBytes, "Missing content cannot replace last document");
    const auto report = success(store.missingAudio());
    require(report.documentHash == saved.documentHash && report.assets.size() == 1 && report.assets.front().hash == audioHash
        && report.assets.front().tracks == std::vector<std::string> { "보컬" }, "Missing audio report lost document identity or usage");
    const auto wrong = temp.path / "wrong.wav";
    write(wrong, wav() + "different");
    expectError(store.relinkAudio(audioHash, wrong, saved.documentHash), "replacement_hash_mismatch");
    expectError(store.relinkAudio(audioHash, source, std::string(64, 'a')), "stale_document");
    expectError(store.relinkAudio(audioHash, source, saved.documentHash, [] { return true; }), "cancelled");
    require(!fs::exists(store.contentPath(ContentKind::audio, audioHash)), "Rejected or cancelled relink created an asset");

    success(store.relinkAudio(audioHash, source, saved.documentHash));
    require(success(store.missingAudio()).assets.empty() && success(store.load()).documentHash == saved.documentHash,
        "Relinking did not restore the exact saved document");

    const auto packed = temp.path / "Portable";
    const auto cancelled = temp.path / "Cancelled";
    expectError(store.pack(cancelled, saved.documentHash, [] { return true; }), "cancelled");
    require(!fs::exists(cancelled), "Cancelled packing published a directory");
    require(success(store.pack(packed, saved.documentHash)) == packed && !fs::exists(packed / ".local"),
        "Packing copied local state or did not publish an independent folder");
    ProjectStore portable(packed);
    require(read(packed / "project.json") == originalBytes && success(portable.load()).project == project
        && read(portable.contentPath(ContentKind::pluginState, pluginHash)) == "abc", "Portable folder lost document, audio or plugin state");
    expectError(store.pack(packed, saved.documentHash), "pack_destination");
    require(read(packed / "project.json") == originalBytes && read(source) == wav(), "Packing changed source or existing destination");

    const auto templatePath = temp.path / "Template";
    expectError(store.pack(templatePath, saved.documentHash, {}, ProjectIdentity { project.id, "Copy" }), "project_identity");
    require(!fs::exists(templatePath), "Project copy published a duplicate identity");

    success(store.packSnapshot(templatePath, full, ProjectIdentity { "template-id", "보컬 템플릿" }));
    ProjectStore templateStore(templatePath);
    const auto templateDocument = success(templateStore.load());
    auto expectedTemplate = project;
    expectedTemplate.id = "template-id";
    expectedTemplate.name = "보컬 템플릿";
    require(templateDocument.project == expectedTemplate && templateDocument.documentHash != saved.documentHash,
        "Template lost the original content or retained its identity");

    const auto copy = temp.path / "New project";
    success(templateStore.pack(copy, templateDocument.documentHash, {}, ProjectIdentity { "new-project-id", "보컬 템플릿" }));
    expectedTemplate.id = "new-project-id";
    require(success(ProjectStore(copy).load()).project == expectedTemplate && read(document) == originalBytes,
        "Template clone changed the original project or lost its copied tracks, audio or plugin state");

    auto future = originalBytes;
    future.replace(future.find("\"schemaVersion\": 1"), std::string("\"schemaVersion\": 1").size(), ("\"schemaVersion\": " + std::to_string(ayotbi::project::latestProjectSchema + 1)));
    write(document, future);
    expectError(store.load(), "unsupported_schema");
    require(read(document) == future, "Unsupported schema is preserved for a compatible reader");
}

void testUnusedMediaArchive()
{
    TempDirectory temp;
    const auto root = temp.path / "project";
    ProjectStore store(root);
    const auto makeAudio = [&](char variant) {
        const auto source = temp.path / "input.wav";
        auto bytes = wav();
        bytes.back() = variant;
        write(source, bytes);
        return success(store.importContent(ContentKind::audio, source));
    };

    const auto savedHash = makeAudio('s');
    const auto recoveryHash = makeAudio('r');
    const auto editingHash = makeAudio('e');
    const auto indexHash = makeAudio('i');
    const auto orphanHash = makeAudio('o');

    auto withAsset = [&](const std::string& hash, Revision revision) {
        auto project = *snapshot("Media archive").project;
        project.assets.emplace(hash, AudioAsset { 48000, 1, { 2 } });
        return ProjectSnapshot { std::make_shared<const Project>(std::move(project)), "generation", revision };
    };

    const auto past = success(store.save(withAsset(savedHash, 1), std::nullopt));
    const auto current = success(store.save(snapshot("Current"), past.documentHash));
    RecoveryRecord record;
    record.source = withAsset(recoveryHash, 2);
    record.baseDocumentHash = current.documentHash;
    success(RecoveryStore(root).save(record));
    const auto tracked = [&]() -> StoreResult<std::set<std::string>> { return std::set { indexHash }; };

    const auto archive = success(store.quarantineUnusedAudio({ editingHash }, tracked));
    require(archive.files == 1 && archive.bytes == wav().size(), "Quarantine did not choose only the orphan");
    for (const auto& hash : { savedHash, recoveryHash, editingHash, indexHash })
        require(fs::is_regular_file(store.contentPath(ContentKind::audio, hash)), "A protected asset was moved");

    const auto active = store.contentPath(ContentKind::audio, orphanHash);
    const auto retained = root / ".local/unused-media" / active.filename();
    const auto items = success(store.archivedAudio());
    require(items.size() == 1 && items.front().hash == orphanHash && !fs::exists(active), "Media archive entry is missing");
    write(active, "another file");
    expectError(store.restoreArchivedAudio(orphanHash), "media_already_present");
    require(read(active) == "another file" && fs::exists(retained), "Conflicting restore altered either copy");
    fs::remove(active);

    success(store.restoreArchivedAudio(orphanHash));
    auto expected = wav();
    expected.back() = 'o';
    require(read(active) == expected && success(store.archivedAudio()).empty(), "Restore changed the original bytes");
    require(success(store.load()).documentHash == current.documentHash, "Media archive changed project.json");

    write(root / ".local/snapshots" / (past.documentHash + ".json"), "{}");
    expectError(store.quarantineUnusedAudio({}, tracked), "snapshot_hash_mismatch");
    require(read(active) == expected, "An invalid snapshot allowed quarantine");
}

void testInterruptedSaves()
{
    for (int i = 0; i < 5; ++i) {
        TempDirectory temp; ProjectStore store(temp.path);
        const auto before = snapshot("before");
        auto after = snapshot("after", 1);
        auto keyed = *after.project;
        keyed.schemaVersion = musicalKeyProjectSchema;
        keyed.musicalKey = MusicalKey { 9, Scale::naturalMinor };
        after.project = std::make_shared<const Project>(std::move(keyed));
        const auto oldHash = success(store.save(before, std::nullopt)).documentHash;
        const auto stage = static_cast<SaveStage>(i);
        const auto interrupted = store.save(after, oldHash, [&](SaveStage current) {
            if (current == stage) throw std::runtime_error("Injected write failure");
        });
        expectError(interrupted, "storage_io");
        if (i >= 1 && i <= 3) expectError(store.save(after, oldHash), "pending_recovery");
        ProjectStore reopened(temp.path);
        const auto loaded = success(reopened.load());
        require(loaded.project == *(i < 3 ? before.project : after.project), "Interrupted save loads one complete revision");
        require(loaded.recovered == (i >= 1 && i <= 3), "Recovery is explicitly reported");
        require(!fs::exists(temp.path / ".local" / "save-journal.json"), "Recovery clears the journal");
        success(reopened.save(after, loaded.documentHash));
    }
    // First save has no previous version; the complete staged snapshot is recoverable.
    TempDirectory first; ProjectStore firstStore(first.path);
    expectError(firstStore.save(snapshot("first"), std::nullopt, [](SaveStage stage) {
        if (stage == SaveStage::journalWritten) throw std::runtime_error("First-save interruption");
    }), "storage_io");
    const auto recovered = success(firstStore.load());
    require(recovered.project.name == "first" && recovered.recovered, "Interrupted first save recovers prepared snapshot");
}

void testSampleTimingRecovery()
{
    TempDirectory temp;
    ProjectStore store(temp.path / "song");
    const auto before = snapshot("before");
    const auto original = success(store.save(before, {}));
    const auto audio = temp.path / "sample.wav";
    write(audio, wav());

    auto timed = *before.project;
    timed.schemaVersion = clipLoopProjectSchema;
    const auto hash = success(store.importContent(ContentKind::audio, audio));
    timed.assets.emplace(hash, AudioAsset { 48000, 1, { 2 } });
    timed.trackOrder = { "audio" };
    timed.tracks.emplace("audio", Track { "Sample" });
    timed.routes.emplace("sample-route", Route { "audio" });
    timed.audioClips.emplace("sample-clip", AudioClip { "audio", hash, {}, {}, { 2 }, {}, {}, 0.0, 90.0, 7,
        ClipLoop<Samples> { { 1 }, { 5 } } });
    const ProjectSnapshot adjusted { std::make_shared<const Project>(timed), before.generation, before.revision + 1 };
    expectError(store.save(adjusted, original.documentHash, [](SaveStage stage) {
        if (stage == SaveStage::documentPublished) throw std::runtime_error("Interrupted sample adjustment save");
    }), "storage_io");
    const auto reopened = success(ProjectStore(temp.path / "song").load());
    require(reopened.recovered && reopened.project == timed && read(store.contentPath(ContentKind::audio, hash)) == wav(),
        "Save recovery lost the loop phase, sample settings or original asset");
}

void testRecoveryValidationAndLock()
{
    TempDirectory temp; ProjectStore store(temp.path);
    const auto before = snapshot("before");
    const auto oldHash = success(store.save(before, std::nullopt)).documentHash;
    const auto interrupted = store.save(snapshot("after", 1), oldHash, [&](SaveStage stage) {
        if (stage == SaveStage::documentPublished) throw std::runtime_error("Simulated process stop");
    });
    expectError(interrupted, "storage_io");
    write(temp.path / "project.json", "{broken");
    const auto loaded = success(store.load());
    require(loaded.project == *before.project && loaded.recovered, "Broken published document recovers previous valid snapshot");
    bool preserved = false;
    for (const auto& entry : fs::directory_iterator(temp.path / ".local" / "snapshots"))
        if (read(entry.path()) == "{broken") preserved = true;
    require(preserved, "Broken document bytes are retained during recovery");
    bool checkedLock = false;
    success(store.save(snapshot("lock-test", 1), loaded.documentHash, [&](SaveStage stage) {
        if (stage == SaveStage::snapshotPrepared) {
            expectError(ProjectStore(temp.path).load(), "storage_io");
            checkedLock = true;
        }
    }));
    require(checkedLock, "Concurrent cooperative operations cannot enter while saving");
    bool invalidHash = false;
    try { (void)store.contentPath(ContentKind::audio, "../../escape"); } catch (const std::invalid_argument&) { invalidHash = true; }
    require(invalidHash, "Hash paths reject traversal");
#ifndef _WIN32
    TempDirectory linked;
    fs::create_directory_symlink(temp.path, linked.path / ".local");
    expectError(ProjectStore(linked.path).load(), "storage_io");
#endif
}

#ifndef _WIN32
void testWriteFailure()
{
    TempDirectory temp; ProjectStore store(temp.path);
    const auto saved = success(store.save(snapshot("intact"), std::nullopt));
    const auto source = temp.path / "large.bin";
    write(source, std::string(1024 * 1024, 'x'));
    const auto pid = ::fork();
    if (pid < 0) throw std::runtime_error("fork failed");
    if (pid == 0) {
        std::signal(SIGXFSZ, SIG_IGN);
        const rlimit limit { 128, 128 };
        if (::setrlimit(RLIMIT_FSIZE, &limit) != 0) ::_exit(88);
        const auto result = store.importContent(ContentKind::pluginState, source);
        const auto* error = std::get_if<StoreError>(&result);
        ::_exit(error && error->code == "storage_io" ? 86 : 87);
    }
    int status = 0;
    require(::waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 86, "OS write-size failure is reported");
    const auto loaded = success(store.load());
    require(loaded.documentHash == saved.documentHash, "Partial content write preserves saved project");
    require(fs::is_empty(temp.path / "plugin-states"), "Partial content is never published");
}

void testProcessTermination()
{
    for (int i = 0; i < 5; ++i) {
        TempDirectory temp; ProjectStore store(temp.path);
        const auto oldHash = success(store.save(snapshot("old"), std::nullopt)).documentHash;
        const auto pid = ::fork();
        if (pid < 0) throw std::runtime_error("fork failed");
        if (pid == 0) {
            (void)store.save(snapshot("new", 1), oldHash, [i](SaveStage stage) {
                if (static_cast<int>(stage) == i) ::_exit(86);
            });
            ::_exit(87);
        }
        int status = 0;
        require(::waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 86, "Child terminates at the requested save stage");
        const auto loaded = success(ProjectStore(temp.path).load());
        require(loaded.project.name == (i < 3 ? "old" : "new"), "Process termination leaves a recoverable complete snapshot");
    }
}
#endif
}
void testPortablePreset()
{
    TempDirectory folder;
    const auto path = folder.path / "보컬.ayotbi-preset";
    CapturedPluginState preset;
    preset.identifier = "VST3-snapshot";
    preset.bytes = { '\0', '\n', 'a', static_cast<char>(0xff) };
    preset.parameters = { { "gain", 0.75 }, { "mix", 0.5 } };
    require(std::holds_alternative<std::monostate>(writePluginPreset(path, preset)), "Portable preset could not be saved");
    const auto reopened = std::get<CapturedPluginState>(readPluginPreset(path));
    require(reopened.format == preset.format && reopened.identifier == preset.identifier && reopened.bytes == preset.bytes
        && reopened.parameters == preset.parameters, "Portable preset lost opaque bytes or parameter IDs");

    auto invalid = preset;
    invalid.parameters["gain"] = 4.0;
    require(std::holds_alternative<StoreError>(writePluginPreset(path, invalid))
        && std::get<CapturedPluginState>(readPluginPreset(path)).bytes == preset.bytes, "Invalid preset overwrote the existing file");
    std::fstream damaged(path, std::ios::binary | std::ios::in | std::ios::out);
    damaged.seekp(-1, std::ios::end);
    damaged.put('z');
    damaged.close();
    require(std::holds_alternative<StoreError>(readPluginPreset(path)), "Preset reader accepted altered state bytes");
}

void testCancelledContent()
{
    TempDirectory temp;
    const auto source = temp.path / "source.wav";
    write(source, std::string(256 * 1024, 'a'));
    ProjectStore store(temp.path / "song");
    int blocks = 0;
    expectError(store.importContent(ContentKind::audio, source, [&] { return ++blocks >= 2; }), "cancelled");
    require(fs::is_empty(temp.path / "song/assets"), "Cancelled import must not publish partial content");
    require(fs::is_empty(temp.path / "song/.local/staging"), "Cancelled import must clean its staged file");
    const auto hash = success(store.importContent(ContentKind::audio, source));
    require(read(store.contentPath(ContentKind::audio, hash)) == read(source), "Retry after cancellation must preserve all source bytes");
}

int main()
{
    try {
        testContentAndSave(); testUnusedMediaArchive(); testInterruptedSaves(); testSampleTimingRecovery(); testRecoveryValidationAndLock(); testCancelledContent(); testPortablePreset();
#ifndef _WIN32
        testWriteFailure(); testProcessTermination();
#endif
        std::cout << checks << " storage checks passed\n"; return 0;
    } catch (const std::exception& e) {
        std::cerr << "Storage test failed after " << checks << " checks: " << e.what() << '\n'; return 1;
    }
}
