#include "RecoveryStore.h"
#include "FileIO.h"
#include "project/ProjectJson.h"

#include <nlohmann/json.hpp>
#include <picosha2.h>
#include <sqlite3.h>
#include <chrono>
#include <limits>
#include <stdexcept>

namespace ayotbi::storage {
namespace {
using Json = nlohmann::json;
constexpr int recoveryVersion = 1;
constexpr std::size_t maxRecoveryBytes = 64 * 1024 * 1024;

std::string hash(std::string_view value) { return picosha2::hash256_hex_string(value.begin(), value.end()); }
bool validHash(const std::string& value)
{
    return value.size() == 64 && value.find_first_not_of("0123456789abcdef") == std::string::npos;
}
void require(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
class Database {
public:
    explicit Database(const std::filesystem::path& root)
    {
        detail::ensureDirectory(root); detail::ensureDirectory(root / ".local");
        const auto path = std::filesystem::canonical(root / ".local") / "recovery.sqlite3";
        for (const auto* suffix : { "", "-wal", "-shm", "-journal" }) { auto sidecar = path; sidecar += suffix; detail::rejectSymlink(sidecar); }
        const auto utf8 = path.u8string();
        const int status = sqlite3_open_v2(reinterpret_cast<const char*>(utf8.c_str()), &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX | SQLITE_OPEN_NOFOLLOW, nullptr);
        if (status != SQLITE_OK) { const std::string message = db_ ? sqlite3_errmsg(db_) : "Cannot open recovery database"; sqlite3_close(db_); db_ = nullptr; throw std::runtime_error(message); }
    }
    ~Database() { sqlite3_close(db_); }
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;
    sqlite3* get() const { return db_; }
    void execute(const char* sql)
    {
        char* message = nullptr;
        if (sqlite3_exec(db_, sql, nullptr, nullptr, &message) != SQLITE_OK) {
            const std::string error = message ? message : sqlite3_errmsg(db_); sqlite3_free(message); throw std::runtime_error(error);
        }
    }
private:
    sqlite3* db_ = nullptr;
};
class Statement {
public:
    Statement(Database& db, const char* sql) : db_(db.get())
    { if (sqlite3_prepare_v2(db_, sql, -1, &statement_, nullptr) != SQLITE_OK) throw std::runtime_error(sqlite3_errmsg(db_)); }
    ~Statement() { sqlite3_finalize(statement_); }
    void text(int index, const std::string& value)
    { if (value.size() > maxRecoveryBytes || sqlite3_bind_text(statement_, index, value.data(), static_cast<int>(value.size()), SQLITE_TRANSIENT) != SQLITE_OK) throw std::runtime_error("Cannot bind recovery text"); }
    void integer(int index, std::int64_t value)
    { if (sqlite3_bind_int64(statement_, index, value) != SQLITE_OK) throw std::runtime_error("Cannot bind recovery integer"); }
    bool next()
    {
        const int status = sqlite3_step(statement_);
        if (status == SQLITE_ROW) return true;
        if (status != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(db_));
        return false;
    }
    std::int64_t integer(int index) const { return sqlite3_column_int64(statement_, index); }
    std::string text(int index) const
    {
        const int bytes = sqlite3_column_bytes(statement_, index);
        require(bytes >= 0 && static_cast<std::size_t>(bytes) <= maxRecoveryBytes, "Recovery value is too large");
        const auto* value = reinterpret_cast<const char*>(sqlite3_column_text(statement_, index));
        return value ? std::string(value, static_cast<std::size_t>(bytes)) : std::string {};
    }
private:
    sqlite3* db_; sqlite3_stmt* statement_ = nullptr;
};
void initialise(Database& db)
{
    (void)sqlite3_limit(db.get(), SQLITE_LIMIT_LENGTH, static_cast<int>(maxRecoveryBytes));
    (void)sqlite3_limit(db.get(), SQLITE_LIMIT_SQL_LENGTH, 64 * 1024);
    require(sqlite3_db_config(db.get(), SQLITE_DBCONFIG_DEFENSIVE, 1, nullptr) == SQLITE_OK, "Cannot configure defensive recovery database");
    require(sqlite3_db_config(db.get(), SQLITE_DBCONFIG_ENABLE_TRIGGER, 0, nullptr) == SQLITE_OK, "Cannot disable recovery triggers");
    {
        Statement version(db, "PRAGMA user_version"); require(version.next(), "Cannot read recovery schema");
        require(version.integer(0) == 0 || version.integer(0) == recoveryVersion, "Unsupported recovery schema; database preserved");
    }
    db.execute("PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL; PRAGMA trusted_schema=OFF;");
    db.execute("CREATE TABLE IF NOT EXISTS recovery (id INTEGER PRIMARY KEY AUTOINCREMENT, created_ms INTEGER NOT NULL, kind INTEGER NOT NULL, payload TEXT NOT NULL, sha256 TEXT NOT NULL); PRAGMA user_version=1;");
}
Json encodeTake(const project::AutomationTake& take)
{
    project::AutomationLane lane { take.address.target, take.address.targetId, take.address.parameterId, take.points };
    return { { "laneId", take.laneId }, { "lane", lane }, { "begin", take.begin.value }, { "end", take.end.value }, { "lastPointId", take.lastPointId } };
}
project::AutomationTake decodeTake(const Json& value)
{
    require(value.is_object() && value.size() == 5, "Invalid automation recovery fields");
    const auto lane = value.at("lane").get<project::AutomationLane>();
    require(value.at("begin").is_number_integer() && value.at("end").is_number_integer(), "Invalid automation recovery time");
    return { value.at("laneId").get<std::string>(), project::automationAddress(lane), { value.at("begin").get<std::int64_t>() },
        { value.at("end").get<std::int64_t>() }, lane.points, value.at("lastPointId").get<std::string>() };
}
std::string hexBytes(const std::vector<char>& bytes)
{
    constexpr char digits[] = "0123456789abcdef"; std::string result; result.reserve(bytes.size() * 2);
    for (const auto value : bytes) { const auto byte = static_cast<unsigned char>(value); result += digits[byte >> 4]; result += digits[byte & 15]; }
    return result;
}
std::vector<char> parseBytes(const std::string& text)
{
    require(text.size() <= 16 * 1024 * 1024 && text.size() % 2 == 0 && text.find_first_not_of("0123456789abcdef") == std::string::npos, "Invalid MIDI recovery encoding");
    const auto digit = [](char value) { return value <= '9' ? value - '0' : value - 'a' + 10; };
    std::vector<char> result; result.reserve(text.size() / 2);
    for (std::size_t index = 0; index < text.size(); index += 2) result.push_back(static_cast<char>(digit(text[index]) * 16 + digit(text[index + 1])));
    return result;
}
std::string encode(const RecoveryRecord& record)
{
    require(record.source.project && project::isObjectId(record.source.generation), "Invalid recovery identity");
    require(!record.baseDocumentHash || validHash(*record.baseDocumentHash), "Invalid recovery base hash");
    require(record.kind == RecoveryKind::modelDraft || record.kind == RecoveryKind::pluginSnapshot || record.kind == RecoveryKind::automationTake || record.kind == RecoveryKind::midiTake, "Invalid recovery kind");
    require(record.automation.has_value() == (record.kind == RecoveryKind::automationTake), "Recovery kind and automation take differ");
    require(record.midi.has_value() == (record.kind == RecoveryKind::midiTake), "Recovery kind and MIDI take differ");
    if (record.midi) {
        const auto& midi = *record.midi; const auto track = record.source.project->tracks.find(midi.trackId);
        require(project::isObjectId(midi.id) && track != record.source.project->tracks.end() && track->second.kind == project::TrackKind::midi && midi.position.value >= 0, "Invalid MIDI recovery target");
        require(midi.bytes.size() >= 26 && midi.bytes.size() <= 8 * 1024 * 1024 && std::string(midi.bytes.data(), 4) == "MThd", "Invalid MIDI recovery file");
    }
    if (record.automation) {
        const auto plan = project::planAutomationTake(*record.source.project, *record.automation);
        require(std::holds_alternative<project::Apply>(plan), "Invalid pending automation take");
    }
    const auto document = project::writeProjectJson(*record.source.project);
    require(std::holds_alternative<std::string>(document), "Invalid recovery project");
    Json payload { { "version", recoveryVersion }, { "kind", static_cast<int>(record.kind) }, { "project", std::get<std::string>(document) }, { "generation", record.source.generation },
        { "revision", record.source.revision }, { "baseDocumentHash", record.baseDocumentHash ? Json(*record.baseDocumentHash) : Json(nullptr) },
        { "automation", record.automation ? encodeTake(*record.automation) : Json(nullptr) },
        { "midi", record.midi ? Json { { "id", record.midi->id }, { "trackId", record.midi->trackId }, { "position", record.midi->position.value }, { "bytes", hexBytes(record.midi->bytes) } } : Json(nullptr) } };
    auto text = payload.dump(); require(text.size() <= maxRecoveryBytes, "Recovery size limit exceeded"); return text;
}
RecoveryRecord decode(Statement& row, ProjectStore& store, bool verifyHashes, bool checkContent = true)
{
    const auto text = row.text(3); require(hash(text) == row.text(4), "Recovery checksum mismatch; row preserved");
    const auto payload = Json::parse(text); require(payload.is_object() && payload.size() == 8 && payload.at("version") == recoveryVersion, "Unsupported recovery payload");
    const auto parsed = project::readProjectJson(payload.at("project").get<std::string>());
    require(std::holds_alternative<project::Project>(parsed), "Invalid recovery project JSON");
    RecoveryRecord result; result.sequence = row.integer(0); result.createdMs = row.integer(1);
    const auto kind = row.integer(2); require(kind >= 0 && kind <= static_cast<int>(RecoveryKind::midiTake), "Invalid stored recovery kind");
    require(payload.at("kind") == kind, "Recovery kind checksum mismatch");
    result.kind = static_cast<RecoveryKind>(kind);
    require(payload.at("revision").is_number_unsigned(), "Invalid recovery revision");
    result.source = { std::make_shared<const project::Project>(std::get<project::Project>(parsed)), payload.at("generation").get<std::string>(), payload.at("revision").get<project::Revision>() };
    if (!payload.at("baseDocumentHash").is_null()) result.baseDocumentHash = payload.at("baseDocumentHash").get<std::string>();
    if (!payload.at("automation").is_null()) result.automation = decodeTake(payload.at("automation"));
    if (!payload.at("midi").is_null()) {
        const auto& midi = payload.at("midi"); require(midi.is_object() && midi.size() == 4 && midi.at("position").is_number_integer(), "Invalid MIDI recovery fields");
        result.midi = RecoveryMidi { midi.at("id").get<std::string>(), midi.at("trackId").get<std::string>(), { midi.at("position").get<std::int64_t>() }, parseBytes(midi.at("bytes").get<std::string>()) };
    }
    (void)encode(result);
    if (checkContent) if (const auto validated = store.validateContent(*result.source.project, verifyHashes); const auto* error = std::get_if<StoreError>(&validated)) {
        if (verifyHashes || !result.midi) throw std::runtime_error(error->code + ": " + error->message);
        result.contentIssue = *error;
    }
    return result;
}
StoreError failure(const std::exception& error) { return { "recovery_io", error.what(), {} }; }
}

StoreResult<RecoveryRecord> RecoveryStore::save(const RecoveryRecord& record, const std::function<void(RecoveryStage)>& observer)
{
    try {
        const auto payload = encode(record); ProjectStore store(root_);
        if (auto validated = store.validateContent(*record.source.project, false); const auto* error = std::get_if<StoreError>(&validated)) return *error;
        detail::ensureDirectory(root_ / ".local"); detail::FileLock lock(root_ / ".local" / "write.lock");
        Database db(root_); initialise(db); db.execute("BEGIN IMMEDIATE");
        if (observer) observer(RecoveryStage::transactionBegun);
        auto result = record; result.createdMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        Statement insert(db, "INSERT INTO recovery(created_ms,kind,payload,sha256) VALUES(?,?,?,?)");
        insert.integer(1, result.createdMs); insert.integer(2, static_cast<int>(result.kind)); insert.text(3, payload); insert.text(4, hash(payload)); (void)insert.next();
        result.sequence = sqlite3_last_insert_rowid(db.get());
        if (observer) observer(RecoveryStage::rowInserted);
        // Keep sixteen recent entries and the latest complete plugin snapshot.
        db.execute("DELETE FROM recovery WHERE id NOT IN (SELECT id FROM recovery ORDER BY id DESC LIMIT 16) AND id <> COALESCE((SELECT MAX(id) FROM recovery WHERE kind=1),-1)");
        db.execute("COMMIT"); detail::syncDirectory(root_ / ".local");
        if (observer) observer(RecoveryStage::committed);
        return result;
    } catch (const std::exception& error) { return failure(error); }
}
StoreResult<RecoveryListing> RecoveryStore::list()
{
    try {
        if (!std::filesystem::exists(root_ / ".local" / "recovery.sqlite3")) return RecoveryListing {};
        detail::FileLock lock(root_ / ".local" / "write.lock");
        return listUnderWriterLock();
    } catch (const std::exception& error) { return failure(error); }
}

StoreResult<RecoveryListing> RecoveryStore::listUnderWriterLock(bool checkContent)
{
    try {
        if (!std::filesystem::exists(root_ / ".local" / "recovery.sqlite3")) return RecoveryListing {};

        Database db(root_);
        initialise(db);
        ProjectStore store(root_);
        Statement rows(db, "SELECT id,created_ms,kind,payload,sha256 FROM recovery ORDER BY id DESC LIMIT 17"); RecoveryListing result;
        while (rows.next()) {
            try {
                auto record = decode(rows, store, false, checkContent);
                if (record.contentIssue) result.rejected.push_back(*record.contentIssue);
                result.records.push_back(std::move(record));
            }
            catch (const std::exception& error) { result.rejected.push_back({ "invalid_recovery", "복구 항목 " + std::to_string(rows.integer(0)) + ": " + error.what(), {} }); }
        }
        return result;
    } catch (const std::exception& error) { return failure(error); }
}
StoreResult<RecoveryRecord> RecoveryStore::read(std::int64_t sequence)
{ return load(sequence, true); }
StoreResult<RecoveryMidi> RecoveryStore::midi(std::int64_t sequence)
{
    auto record = load(sequence, false);
    if (const auto* error = std::get_if<StoreError>(&record)) return *error;
    auto& midi = std::get<RecoveryRecord>(record).midi;
    if (!midi) return StoreError { "missing_recovery_midi", "선택한 항목에 MIDI 원본이 없습니다.", {} };
    return std::move(*midi);
}
StoreResult<RecoveryRecord> RecoveryStore::load(std::int64_t sequence, bool checkContent)
{
    try {
        if (sequence <= 0 || !std::filesystem::exists(root_ / ".local" / "recovery.sqlite3")) return StoreError { "missing_recovery", "복구 항목이 없습니다.", {} };
        detail::FileLock lock(root_ / ".local" / "write.lock"); Database db(root_); initialise(db); ProjectStore store(root_);
        Statement row(db, "SELECT id,created_ms,kind,payload,sha256 FROM recovery WHERE id=?"); row.integer(1, sequence);
        if (!row.next()) return StoreError { "missing_recovery", "복구 항목이 없습니다.", {} };
        return decode(row, store, true, checkContent);
    } catch (const std::exception& error) { return failure(error); }
}
}
