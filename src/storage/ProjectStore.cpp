#include "ProjectStore.h"
#include "FileIO.h"
#include "RecoveryStore.h"

#include <nlohmann/json.hpp>
#include <picosha2.h>

#include <algorithm>
#include <array>
#include <fstream>
#include <stdexcept>

namespace ayotbi::storage {
namespace {
namespace fs = std::filesystem;
using Json = nlohmann::json;
using namespace detail;

bool validHash(const std::string& hash)
{
    return hash.size() == 64 && std::all_of(hash.begin(), hash.end(), [](char ch) {
        return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
    });
}
std::string hashText(std::string_view text)
{
    return picosha2::hash256_hex_string(text.begin(), text.end());
}
std::string hashStream(std::istream& stream, StagedFile* destination = nullptr,
    const std::function<bool()>& cancelled = {})
{
    picosha2::hash256_one_by_one hasher;
    std::array<char, 64 * 1024> buffer;
    while (stream) {
        if (cancelled && cancelled()) throw std::runtime_error("Content import cancelled");
        stream.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto count = static_cast<std::size_t>(stream.gcount());
        hasher.process(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(count));
        if (destination) destination->append({ buffer.data(), count });
    }
    if (!stream.eof()) throw std::runtime_error("Content read failed");
    hasher.finish();
    return picosha2::get_hash_hex_string(hasher);
}
std::string hashFile(const fs::path& path, const std::function<bool()>& cancelled = {})
{
    requireRegularFile(path);
    std::ifstream stream(path, std::ios::binary);
    if (!stream) throw std::runtime_error("Cannot open content");
    return hashStream(stream, nullptr, cancelled);
}
void storeSnapshot(const fs::path& local, const std::string& text)
{
    const auto path = local / "snapshots" / (hashText(text) + ".json");
    rejectSymlink(path);
    if (fs::exists(path)) {
        if (readText(path) != text) throw std::runtime_error("Existing snapshot has an invalid hash");
    } else {
        atomicWrite(local / "staging", path, text);
    }
}
StoreError ioError(const std::exception& error) { return { "storage_io", error.what(), {} }; }

StoreResult<project::Project> parseDocument(const std::string& text)
{
    auto parsed = project::readProjectJson(text);
    if (auto* issues = std::get_if<project::ValidationIssues>(&parsed)) {
        const auto unsupported = std::ranges::any_of(*issues, [](const auto& issue) { return issue.code == "unsupported_schema"; });
        return StoreError { unsupported ? "unsupported_schema" : "invalid_project", "Project document failed validation", std::move(*issues) };
    }
    return std::get<project::Project>(std::move(parsed));
}

StoreError staleMediaDocument()
{
    return { "stale_document", "Project changed. Reopen it before moving or reconnecting media.", {} };
}

}

ProjectStore::ProjectStore(fs::path root) : root_(std::move(root)) {}

StoreResult<std::monostate> ProjectStore::validateContent(const project::Project& project, bool verifyHashes) const
{
    try {
        const auto document = project::writeProjectJson(project);
        if (const auto* errors = std::get_if<project::ValidationIssues>(&document)) return StoreError { "invalid_project", "Invalid project", *errors };
        const auto validated = validateDocument(std::get<std::string>(document), verifyHashes);
        if (const auto* error = std::get_if<StoreError>(&validated)) return *error;
        return std::monostate {};
    } catch (const std::exception& error) { return ioError(error); }
}

void ProjectStore::prepare() const
{
    if (root_.empty()) throw std::invalid_argument("Project root is required");
    ensureDirectory(root_);
    ensureDirectory(root_ / ".local");
    ensureDirectory(root_ / ".local" / "staging");
    ensureDirectory(root_ / ".local" / "snapshots");
    ensureDirectory(root_ / "assets");
    ensureDirectory(root_ / "plugin-states");
    syncDirectory(root_ / ".local");
    syncDirectory(root_);
}

fs::path ProjectStore::contentPath(ContentKind kind, const std::string& hash) const
{
    if (!validHash(hash)) throw std::invalid_argument("Content requires a lowercase SHA-256 hash");
    if (kind == ContentKind::audio) return root_ / "assets" / (hash + ".wav");
    if (kind == ContentKind::pluginState) return root_ / "plugin-states" / (hash + ".bin");
    throw std::invalid_argument("Unknown content kind");
}

StoreResult<std::string> ProjectStore::importContent(ContentKind kind, const fs::path& source,
    const std::function<bool()>& cancelled)
{
    try {
        if (kind != ContentKind::audio && kind != ContentKind::pluginState)
            return StoreError { "invalid_content_kind", "Unknown content kind", {} };
        prepare();
        FileLock lock(root_ / ".local" / "write.lock");
        if (!fs::is_regular_file(source)) return StoreError { "invalid_source", "Source must be a regular file", {} };
        std::ifstream input(source, std::ios::binary);
        if (!input) return StoreError { "invalid_source", "Cannot open source", {} };
        StagedFile staged(root_ / ".local" / "staging");
        const auto hash = hashStream(input, &staged, cancelled);
        staged.finish();
        const auto destination = contentPath(kind, hash);
        rejectSymlink(destination);
        if (fs::exists(destination)) {
            if (hashFile(destination, cancelled) != hash) return StoreError { "content_hash_mismatch", "Existing content does not match its name", {} };
        } else {
            replaceFile(staged.path(), destination);
        }
        return hash;
    } catch (const std::exception& error) {
        if (cancelled && cancelled()) return StoreError { "cancelled", "Content import cancelled", {} };
        return ioError(error);
    }
}

StoreResult<std::string> ProjectStore::importPluginState(std::span<const char> bytes)
{
    if (bytes.size() > 64 * 1024 * 1024)
        return StoreError { "plugin_state_too_large", "Plugin state exceeds 64 MiB", {} };
    try {
        prepare();
        FileLock lock(root_ / ".local" / "write.lock");
        const auto hash = picosha2::hash256_hex_string(bytes.begin(), bytes.end());
        const auto destination = contentPath(ContentKind::pluginState, hash);
        rejectSymlink(destination);
        if (fs::exists(destination)) {
            if (hashFile(destination) != hash)
                return StoreError { "content_hash_mismatch", "Existing content does not match its name", {} };
        } else {
            StagedFile staged(root_ / ".local" / "staging");
            staged.append(bytes);
            staged.finish();
            replaceFile(staged.path(), destination);
        }
        return hash;
    } catch (const std::exception& error) { return ioError(error); }
}

StoreResult<project::Project> ProjectStore::validateDocument(const std::string& text, bool verifyHashes) const
{
    auto parsed = parseDocument(text);
    if (const auto* error = std::get_if<StoreError>(&parsed)) return *error;

    auto candidate = std::get<project::Project>(std::move(parsed));
    const auto verify = [&](ContentKind kind, const std::string& hash) -> std::optional<StoreError> {
        const auto path = contentPath(kind, hash);
        rejectSymlink(path);
        if (!fs::exists(path)) return StoreError { "missing_content", "A referenced content file is missing: " + hash, {} };
        requireRegularFile(path);
        if (verifyHashes && hashFile(path) != hash) return StoreError { "content_hash_mismatch", "Content does not match its hash: " + hash, {} };
        return std::nullopt;
    };
    for (const auto& [hash, asset] : candidate.assets) {
        (void)asset;
        if (const auto error = verify(ContentKind::audio, hash)) return *error;
    }
    for (const auto& [id, plugin] : candidate.plugins) {
        (void)id;
        if (plugin.stateHash) if (const auto error = verify(ContentKind::pluginState, *plugin.stateHash)) return *error;
    }
    return candidate;
}

StoreResult<StoredProject> ProjectStore::load()
{
    try {
        prepare();
        const auto local = root_ / ".local";
        FileLock lock(local / "write.lock");
        const auto document = root_ / "project.json";
        const auto journalPath = local / "save-journal.json";
        rejectSymlink(document);
        rejectSymlink(journalPath);
        std::optional<std::string> previous;
        std::optional<std::string> next;
        if (fs::exists(journalPath)) {
            const auto journal = Json::parse(readText(journalPath, 4096));
            if (!journal.is_object() || journal.size() != 5 || journal.at("version") != 1)
                return StoreError { "invalid_journal", "Unsupported or malformed save journal", {} };
            next = journal.at("nextHash").get<std::string>();
            if (!journal.at("previousHash").is_null()) previous = journal.at("previousHash").get<std::string>();
            if (!validHash(*next) || (previous && !validHash(*previous))
                || !journal.at("generation").is_string() || !journal.at("revision").is_number_unsigned())
                return StoreError { "invalid_journal", "Invalid save journal fields", {} };
        }
        StoreResult<project::Project> candidate = StoreError { "missing_project", "Project document does not exist", {} };
        std::string text;
        if (fs::exists(document)) {
            text = readText(document);
            candidate = validateDocument(text);
            if (const auto* error = std::get_if<StoreError>(&candidate); error && error->code == "unsupported_schema") return *error;
        }
        bool recovered = false;
        if (std::holds_alternative<StoreError>(candidate)) {
            if (!next) return std::get<StoreError>(std::move(candidate));
            // Only an interrupted local save authorizes replacing a broken document.
            const auto recoveryHash = previous ? *previous : *next;
            const auto backup = local / "snapshots" / (recoveryHash + ".json");
            const auto backupText = readText(backup);
            if (hashText(backupText) != recoveryHash) return StoreError { "snapshot_hash_mismatch", "Recovery snapshot failed its hash check", {} };
            auto restored = validateDocument(backupText);
            if (const auto* error = std::get_if<StoreError>(&restored)) return *error;
            if (!text.empty()) storeSnapshot(local, text); // Preserve broken bytes before recovery.
            atomicWrite(local / "staging", document, backupText);
            text = backupText;
            candidate = std::move(restored);
            recovered = true;
        }
        const auto hash = hashText(text);
        if (next) {
            if (hash != *next && (!previous || hash != *previous))
                return StoreError { "journal_conflict", "Project changed outside the interrupted save; automatic recovery refused", {} };
            removeFile(journalPath);
            recovered = true;
        }
        return StoredProject { std::get<project::Project>(std::move(candidate)), hash, recovered };
    } catch (const std::exception& error) { return ioError(error); }
}

StoreResult<MissingAudioReport> ProjectStore::missingAudio()
{
    try {
        prepare();
        FileLock lock(root_ / ".local" / "write.lock");
        const auto text = readText(root_ / "project.json");
        auto parsed = parseDocument(text);
        if (const auto* error = std::get_if<StoreError>(&parsed)) return *error;

        const auto& project = std::get<project::Project>(parsed);
        MissingAudioReport result { hashText(text), {} };
        std::map<std::string, std::set<project::Id>> trackReferences;
        for (const auto& [id, clip] : project.audioClips) {
            (void)id;
            trackReferences[clip.assetHash].insert(clip.trackId);
        }
        for (const auto& [id, group] : project.takeGroups) {
            (void)id;
            for (const auto& [take, clip] : group.audioTakes) {
                (void)take;
                trackReferences[clip.assetHash].insert(group.trackId);
            }
        }
        for (const auto& [track, info] : project.tracks) {
            if (info.frozen) trackReferences[info.frozen->assetHash].insert(track);
            for (const auto& [note, pad] : info.drumPads) trackReferences[pad.assetHash].insert(track);
        }

        for (const auto& [hash, asset] : project.assets) {
            const auto file = contentPath(ContentKind::audio, hash);
            rejectSymlink(file);
            if (fs::exists(file)) continue;

            MissingAudio missing { hash, asset, {} };
            for (const auto& id : trackReferences[hash]) missing.tracks.push_back(project.tracks.at(id).name);
            result.assets.push_back(std::move(missing));
        }
        return result;
    } catch (const std::exception& error) { return ioError(error); }
}

StoreResult<std::monostate> ProjectStore::relinkAudio(const std::string& hash, const fs::path& candidate,
    const std::string& expectedDocumentHash, const std::function<bool()>& cancelled)
{
    try {
        prepare();
        const auto local = root_ / ".local";
        FileLock lock(local / "write.lock");
        const auto text = readText(root_ / "project.json");
        if (hashText(text) != expectedDocumentHash) return staleMediaDocument();

        const auto parsed = parseDocument(text);
        if (const auto* error = std::get_if<StoreError>(&parsed)) return *error;
        if (!std::get<project::Project>(parsed).assets.contains(hash))
            return StoreError { "unknown_audio", "Project does not reference this audio asset", {} };

        const auto output = contentPath(ContentKind::audio, hash);
        rejectSymlink(output);
        if (fs::exists(output)) {
            if (hashFile(output, cancelled) == hash) return std::monostate {};
            return StoreError { "content_hash_mismatch", "Existing project audio differs from its recorded hash", {} };
        }

        requireRegularFile(candidate);
        std::ifstream audio(candidate, std::ios::binary);
        if (!audio) return StoreError { "invalid_source", "Cannot open replacement audio", {} };

        StagedFile staged(local / "staging");
        const auto restored = hashStream(audio, &staged, cancelled);
        if (restored != hash) return StoreError { "replacement_hash_mismatch", "Selected audio differs from the original project media", {} };

        staged.finish();
        if (cancelled && cancelled()) return StoreError { "cancelled", "Audio reconnection cancelled", {} };
        if (fs::exists(output)) {
            if (hashFile(output, cancelled) == hash) return std::monostate {};
            return StoreError { "content_hash_mismatch", "Project audio changed while reconnecting media", {} };
        }

        publishNewFile(staged.path(), output);
        return std::monostate {};
    } catch (const std::exception& error) {
        if (cancelled && cancelled()) return StoreError { "cancelled", "Audio reconnection cancelled", {} };
        return ioError(error);
    }
}

StoreResult<fs::path> ProjectStore::pack(const fs::path& requested, const std::string& expectedDocumentHash,
    const std::function<bool()>& cancelled, const std::optional<ProjectIdentity>& identity)
{
    try {
        prepare();
        const auto local = root_ / ".local";
        FileLock lock(local / "write.lock");
        if (fs::exists(local / "save-journal.json"))
            return StoreError { "pending_recovery", "Reopen the project to recover its pending save before packing", {} };

        auto text = readText(root_ / "project.json");
        if (hashText(text) != expectedDocumentHash) return staleMediaDocument();

        auto loaded = validateDocument(text, false);
        if (const auto* error = std::get_if<StoreError>(&loaded)) return *error;

        return packDocument(requested, std::get<project::Project>(std::move(loaded)), std::move(text), identity, cancelled);
    } catch (const std::exception& error) { return ioError(error); }
}

StoreResult<fs::path> ProjectStore::packSnapshot(const fs::path& requested, const project::ProjectSnapshot& snapshot,
    const ProjectIdentity& identity, const std::function<bool()>& cancelled)
{
    try {
        if (!snapshot.project) return StoreError { "invalid_snapshot", "Project snapshot is missing", {} };

        prepare();
        FileLock lock(root_ / ".local" / "write.lock");
        return packDocument(requested, *snapshot.project, {}, identity, cancelled);
    } catch (const std::exception& error) { return ioError(error); }
}

StoreResult<fs::path> ProjectStore::packDocument(const fs::path& requested, project::Project project, std::string document,
    const std::optional<ProjectIdentity>& identity, const std::function<bool()>& cancelled)
{
    const auto destination = fs::absolute(requested).lexically_normal();
    const auto parent = destination.parent_path();
    rejectSymlink(parent);
    rejectSymlink(destination);
    if (!fs::is_directory(parent) || fs::exists(destination))
        return StoreError { "pack_destination", "Choose an unused folder in an existing destination directory", {} };

    if (identity) {
        if (identity->id == project.id)
            return StoreError { "project_identity", "A project copy requires a new identity", {} };

        project.id = identity->id;
        project.name = identity->name;
        auto serialised = project::writeProjectJson(project);
        if (const auto* errors = std::get_if<project::ValidationIssues>(&serialised))
            return StoreError { "invalid_project", "Project copy has an invalid name or ID", *errors };

        document = std::get<std::string>(std::move(serialised));
    }

    if (document.size() > 64 * 1024 * 1024)
        return StoreError { "document_too_large", "Project document exceeds 64 MiB", {} };

    StagedDirectory staged(parent);
    ProjectStore packed(staged.path());
    packed.prepare();
    const auto copied = copyProjectContentTo(packed, { std::make_shared<const project::Project>(std::move(project)) }, cancelled);
    if (const auto* error = std::get_if<StoreError>(&copied)) return *error;

    atomicWrite(staged.path() / ".local/staging", staged.path() / "project.json", document);
    fs::remove_all(staged.path() / ".local");
    syncDirectory(staged.path());
    if (cancelled && cancelled()) return StoreError { "cancelled", "Project packing cancelled", {} };

    staged.publish(destination);
    return destination;
}

StoreResult<std::monostate> ProjectStore::copyProjectContentTo(ProjectStore& destination,
    const std::vector<std::shared_ptr<const project::Project>>& projects, const std::function<bool()>& cancelled) const
{
    std::set<std::pair<ContentKind, std::string>> references;
    for (const auto& project : projects) {
        for (const auto& [hash, asset] : project->assets)
            references.emplace(ContentKind::audio, hash);
        for (const auto& [id, plugin] : project->plugins)
            if (plugin.stateHash) references.emplace(ContentKind::pluginState, *plugin.stateHash);
    }

    for (const auto& [kind, hash] : references) {
        const auto copied = destination.importContent(kind, contentPath(kind, hash), cancelled);
        if (const auto* error = std::get_if<StoreError>(&copied)) return *error;
        if (std::get<std::string>(copied) != hash)
            return StoreError { "content_hash_mismatch", "Project content changed while copying", {} };
    }
    return std::monostate {};
}

StoreResult<std::vector<ArchivedAudio>> ProjectStore::archivedAudio()
{
    try {
        prepare();
        const auto local = root_ / ".local";
        FileLock lock(local / "write.lock");
        const auto archive = local / "unused-media";
        ensureDirectory(archive);

        std::vector<ArchivedAudio> result;
        for (const auto& entry : fs::directory_iterator(archive)) {
            const auto& path = entry.path();
            const auto hash = path.stem().string();
            if (path.extension() != ".wav" || !validHash(hash)) continue;

            requireRegularFile(path);
            result.push_back({ hash, entry.file_size() });
        }

        std::ranges::sort(result, {}, &ArchivedAudio::hash);
        return result;
    } catch (const std::exception& error) { return ioError(error); }
}

StoreResult<CacheCollection> ProjectStore::quarantineUnusedAudio(std::set<std::string> protectedHashes,
    const std::function<StoreResult<std::set<std::string>>()>& trackedAudio)
{
    try {
        prepare();
        const auto local = root_ / ".local";
        FileLock lock(local / "write.lock");
        const auto journal = local / "save-journal.json";
        rejectSymlink(journal);
        if (fs::exists(journal))
            return StoreError { "pending_recovery", "중단된 저장을 먼저 복구한 뒤 미디어를 정리해주세요.", {} };

        const auto protectAssets = [&](const project::Project& project) {
            for (const auto& [hash, asset] : project.assets) {
                (void)asset;
                protectedHashes.insert(hash);
            }
        };
        const auto protectDocument = [&](const fs::path& path, bool snapshot) -> std::optional<StoreError> {
            const auto text = readText(path);
            if (snapshot && hashText(text) != path.stem().string())
                return StoreError { "snapshot_hash_mismatch", "저장 스냅샷의 해시가 일치하지 않습니다.", {} };

            auto parsed = parseDocument(text);
            if (const auto* error = std::get_if<StoreError>(&parsed)) return *error;

            protectAssets(std::get<project::Project>(parsed));
            return std::nullopt;
        };

        const auto document = root_ / "project.json";
        rejectSymlink(document);
        if (fs::exists(document))
            if (auto error = protectDocument(document, false)) return *error;

        for (const auto& entry : fs::directory_iterator(local / "snapshots")) {
            const auto& path = entry.path();
            if (path.extension() != ".json" || !validHash(path.stem().string())) continue;
            if (auto error = protectDocument(path, true)) return *error;
        }

        auto recovery = RecoveryStore(root_).listUnderWriterLock(false);
        if (const auto* error = std::get_if<StoreError>(&recovery)) return *error;

        const auto& listing = std::get<RecoveryListing>(recovery);
        for (const auto& error : listing.rejected)
            if (error.code == "invalid_recovery") return error;
        for (const auto& record : listing.records) protectAssets(*record.source.project);

        auto tracked = trackedAudio();
        if (const auto* error = std::get_if<StoreError>(&tracked)) return *error;

        protectedHashes.merge(std::get<std::set<std::string>>(tracked));
        const auto archive = local / "unused-media";
        ensureDirectory(archive);

        struct Move { fs::path source, destination; std::uintmax_t bytes; };
        std::vector<Move> moves;
        for (const auto& entry : fs::directory_iterator(root_ / "assets")) {
            const auto& path = entry.path();
            const auto hash = path.stem().string();
            if (path.extension() != ".wav" || !validHash(hash) || protectedHashes.contains(hash)) continue;

            const auto destination = archive / path.filename();
            rejectSymlink(destination);
            if (fs::exists(destination)) continue;
            if (hashFile(path) != hash)
                return StoreError { "content_hash_mismatch", "해시가 일치하지 않는 미디어를 발견했습니다.", {} };

            moves.push_back({ path, destination, entry.file_size() });
        }

        CacheCollection result;
        for (const auto& move : moves) {
            publishNewFile(move.source, move.destination);
            ++result.files;
            result.bytes += move.bytes;
        }

        return result;
    } catch (const std::exception& error) { return ioError(error); }
}

StoreResult<std::monostate> ProjectStore::restoreArchivedAudio(const std::string& hash)
{
    try {
        const auto destination = contentPath(ContentKind::audio, hash);
        prepare();
        const auto local = root_ / ".local";
        FileLock lock(local / "write.lock");
        const auto archive = local / "unused-media";
        ensureDirectory(archive);
        const auto source = archive / destination.filename();

        if (hashFile(source) != hash)
            return StoreError { "content_hash_mismatch", "보관한 WAV의 해시가 일치하지 않습니다.", {} };

        rejectSymlink(destination);
        if (fs::exists(destination))
            return StoreError { "media_already_present", "같은 이름의 WAV가 assets 폴더에 있습니다. 두 파일을 보존했습니다.", {} };

        publishNewFile(source, destination);
        return std::monostate {};
    } catch (const std::exception& error) { return ioError(error); }
}

StoreResult<SaveResult> ProjectStore::save(const project::ProjectSnapshot& snapshot,
    std::optional<std::string> expectedDocumentHash, const std::function<void(SaveStage)>& observer)
{
    try {
        if (!snapshot.project || snapshot.generation.empty() || snapshot.generation.size() > 128)
            return StoreError { "invalid_snapshot", "Snapshot requires a project and activation generation", {} };
        if (expectedDocumentHash && !validHash(*expectedDocumentHash))
            return StoreError { "invalid_expected_hash", "Expected document hash is invalid", {} };
        auto serialised = project::writeProjectJson(*snapshot.project);
        if (auto* issues = std::get_if<project::ValidationIssues>(&serialised))
            return StoreError { "invalid_project", "Cannot save an invalid project", std::move(*issues) };
        const auto text = std::get<std::string>(std::move(serialised));
        if (text.size() > 64 * 1024 * 1024) return StoreError { "document_too_large", "Project document exceeds 64 MiB", {} };
        prepare();
        const auto local = root_ / ".local";
        FileLock lock(local / "write.lock");
        const auto journalPath = local / "save-journal.json";
        rejectSymlink(journalPath);
        if (fs::exists(journalPath)) return StoreError { "pending_recovery", "Load and recover the interrupted save before saving again", {} };
        auto validated = validateDocument(text);
        if (const auto* error = std::get_if<StoreError>(&validated)) return *error;
        const auto document = root_ / "project.json";
        rejectSymlink(document);
        std::optional<std::string> oldHash;
        std::string oldText;
        if (fs::exists(document)) { oldText = readText(document); oldHash = hashText(oldText); }
        const auto nextHash = hashText(text);
        if (oldHash && *oldHash == nextHash) return SaveResult { nextHash };
        if (oldHash != expectedDocumentHash)
            return StoreError { "stale_document", "Project changed since the caller loaded it", {} };
        if (oldHash) {
            auto old = validateDocument(oldText);
            if (const auto* error = std::get_if<StoreError>(&old)) return *error;
            storeSnapshot(local, oldText);
        }
        storeSnapshot(local, text);
        if (observer) observer(SaveStage::snapshotPrepared);
        const Json journal { { "version", 1 }, { "previousHash", oldHash ? Json(*oldHash) : Json(nullptr) },
                             { "nextHash", nextHash }, { "generation", snapshot.generation }, { "revision", snapshot.revision } };
        atomicWrite(local / "staging", journalPath, journal.dump(2) + "\n");
        if (observer) observer(SaveStage::journalWritten);
        StagedFile staged(local / "staging");
        staged.append({ text.data(), text.size() });
        staged.finish();
        if (observer) observer(SaveStage::documentStaged);
        replaceFile(staged.path(), document);
        if (observer) observer(SaveStage::documentPublished);
        removeFile(journalPath);
        if (observer) observer(SaveStage::journalCleared);
        return SaveResult { nextHash };
    } catch (const std::exception& error) { return ioError(error); }
}
}
