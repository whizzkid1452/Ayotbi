#include "ProjectStore.h"
#include "FileIO.h"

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
    auto parsed = project::readProjectJson(text);
    if (auto* issues = std::get_if<project::ValidationIssues>(&parsed)) {
        const auto unsupported = std::any_of(issues->begin(), issues->end(), [](const auto& issue) { return issue.code == "unsupported_schema"; });
        return StoreError { unsupported ? "unsupported_schema" : "invalid_project", "Project document failed validation", std::move(*issues) };
    }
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
