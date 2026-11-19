#include "storage/RecoveryStore.h"
#include "storage/FileIO.h"

#include <sqlite3.h>
#include <fstream>
#include <iostream>
#include <random>
#ifndef _WIN32
#include <sys/wait.h>
#include <csignal>
#include <unistd.h>
#endif

using namespace ayotbi;
namespace fs = std::filesystem;
namespace {
int checks = 0;
void require(bool value, const std::string& message) { ++checks; if (!value) throw std::runtime_error(message); }
template <class T> T success(storage::StoreResult<T> value)
{
    if (const auto* error = std::get_if<storage::StoreError>(&value)) throw std::runtime_error(error->code + ": " + error->message);
    ++checks; return std::get<T>(std::move(value));
}
struct Folder {
    fs::path root = fs::temp_directory_path() / ("ayotbi-recovery-한글-" + std::to_string(std::random_device {}()));
    Folder() { fs::create_directory(root); }
    ~Folder() { std::error_code error; fs::remove_all(root, error); }
};
project::Project model(std::string name = "복구 곡")
{
    project::Project p; p.id = "song"; p.name = std::move(name);
    p.tracks.emplace("a", project::Track { "보컬" }); p.trackOrder = { "a" }; p.routes.emplace("out", project::Route { "a" }); return p;
}
storage::RecoveryRecord record(project::Project p = model())
{
    storage::RecoveryRecord r; r.source = { std::make_shared<const project::Project>(std::move(p)), "activation", 5 }; return r;
}
std::string readFile(const fs::path& path) { std::ifstream input(path, std::ios::binary); return { std::istreambuf_iterator<char>(input), {} }; }
void writeFile(const fs::path& path, std::string_view value) { std::ofstream output(path, std::ios::binary); output << value; require(static_cast<bool>(output), "Cannot write fixture"); }
void sql(const fs::path& root, const char* statement)
{
    sqlite3* db = nullptr; const auto path = (root / ".local" / "recovery.sqlite3").u8string();
    require(sqlite3_open(reinterpret_cast<const char*>(path.c_str()), &db) == SQLITE_OK, "Cannot open fixture database");
    const int status = sqlite3_exec(db, statement, nullptr, nullptr, nullptr); const std::string message = sqlite3_errmsg(db); sqlite3_close(db);
    require(status == SQLITE_OK, message);
}
void testSnapshotsAndTakes()
{
    Folder folder; storage::ProjectStore store(folder.root); storage::RecoveryStore recovery(folder.root);
    project::Editor editor(model(), "activation");
    const auto published = success(store.save(editor.snapshot(), {})); const auto document = readFile(folder.root / "project.json");
    require(editor.execute({ "rename", "activation", 0, project::Apply { { project::SetSettings { "저장 전 편집" } } } }).accepted, "Cannot prepare edit");
    auto grouped = editor.snapshot().project->tracks.at("a");
    grouped.folderId = "recovery-folder";
    require(editor.execute({ "group", "activation", 1, project::Apply { {
        project::Put<project::TrackFolder> { "recovery-folder", { "보컬", {}, true, true } },
        project::Put<project::Track> { "a", std::move(grouped), project::PutMode::replace }
    } } }).accepted, "Cannot prepare folder recovery");
    const auto before = editor.snapshot();
    auto r = record(); r.source = before; r.baseDocumentHash = published.documentHash; r.kind = storage::RecoveryKind::pluginSnapshot;
    const auto saved = success(recovery.save(r));
    require(saved.sequence > 0 && saved.createdMs > 0, "Recovery sequence/time missing");
    require(readFile(folder.root / "project.json") == document && editor.snapshot().project == before.project && editor.snapshot().revision == before.revision && editor.canUndo(), "Autosave changed document, model, revision or Undo");
    storage::RecoveryStore reopened(folder.root); const auto restored = success(reopened.read(saved.sequence));
    require(*restored.source.project == *before.project && restored.source.generation == before.generation && restored.source.revision == before.revision && restored.baseDocumentHash == r.baseDocumentHash && restored.kind == storage::RecoveryKind::pluginSnapshot, "Reopened snapshot identity differs");
    auto draft = r; draft.kind = storage::RecoveryKind::automationTake;
    draft.automation = project::AutomationTake { "gain-lane", { project::AutomationTarget::trackGain, "a", {} }, { 0 }, { 960 }, { { "first", { { 0 }, -12 } }, { "last", { { 960 }, -3 } } }, "last" };
    const auto take = success(reopened.read(success(reopened.save(draft)).sequence));
    require(take.automation && take.automation->points == draft.automation->points && take.automation->lastPointId == "last", "Pending automation lost stable IDs/values");
    project::Editor candidate(*take.source.project, "recovered"); auto planned = project::planAutomationTake(*take.source.project, *take.automation);
    require(candidate.execute({ "take", "recovered", 0, std::get<project::Apply>(planned) }).accepted, "Recovered automation cannot be applied");
    require(candidate.execute({ "undo", "recovered", 1, project::Undo {} }).accepted && *candidate.snapshot().project == *take.source.project, "Recovered automation cannot be undone exactly");
    draft.automation->points.at("last").value = 999;
    require(std::holds_alternative<storage::StoreError>(reopened.save(draft)), "Invalid automation was stored");
    const auto count = success(recovery.list()).records.size();
    const auto failed = recovery.save(record(model("must roll back")), [](auto stage) { if (stage == storage::RecoveryStage::rowInserted) throw std::runtime_error("Injected write failure"); });
    require(std::holds_alternative<storage::StoreError>(failed) && success(recovery.list()).records.size() == count, "Interrupted transaction was published");
    require(readFile(folder.root / "project.json") == document, "Recovery write changed published project");
}
void testContentAndCorruption()
{
    Folder folder; storage::ProjectStore store(folder.root); storage::RecoveryStore recovery(folder.root);
    const std::string bytes = "opaque full plugin state";
    const auto hash = success(store.importPluginState(std::span(bytes.data(), bytes.size())));
    auto p = model(); p.plugins.emplace("fx", project::Plugin { project::PluginFormat::vst3, "effect", hash, {}, true }); p.tracks.at("a").pluginChain = { "fx" };
    const auto good = success(recovery.save(record(p))); require(success(recovery.read(good.sequence)).source.project->plugins.at("fx").bypassed, "Recovery lost plugin bypass");
    const auto empty = success(recovery.save(record()));
    fs::remove(store.contentPath(storage::ContentKind::pluginState, hash));
    const auto missing = success(recovery.list()); require(missing.records.size() == 1 && missing.records.front().sequence == empty.sequence && missing.rejected.size() == 1, "Missing content was hidden or invalidated a good older row");
    require(std::holds_alternative<storage::StoreError>(recovery.save(record(p))), "Missing plugin content was accepted");
    sql(folder.root, "UPDATE recovery SET payload='broken' WHERE id=(SELECT MAX(id) FROM recovery)");
    const auto corrupted = success(recovery.list()); require(corrupted.records.empty() && corrupted.rejected.size() == 2, "Corrupt row silently accepted");
    sql(folder.root, "PRAGMA user_version=99");
    require(std::holds_alternative<storage::StoreError>(recovery.list()), "Unknown SQLite schema was overwritten");
    sql(folder.root, "PRAGMA user_version=1"); require(success(recovery.list()).rejected.size() == 2, "Unknown schema error destroyed records");
#ifndef _WIN32
    Folder links; fs::create_directory(links.root / ".local"); const auto foreign = links.root / "untouched"; writeFile(foreign, "keep");
    fs::create_symlink(foreign, links.root / ".local" / "recovery.sqlite3");
    require(std::holds_alternative<storage::StoreError>(storage::RecoveryStore(links.root).save(record())) && readFile(foreign) == "keep", "Recovery followed a symbolic link");
#endif
}
void testRetentionAndCache()
{
    Folder folder; storage::ProjectStore store(folder.root); storage::RecoveryStore recovery(folder.root);
    auto complete = record(); complete.kind = storage::RecoveryKind::pluginSnapshot; const auto full = success(recovery.save(complete));
    for (int i = 0; i < 24; ++i) (void)success(recovery.save(record(model("draft " + std::to_string(i)))));
    const auto listing = success(recovery.list()); require(listing.records.size() == 17 && listing.records.back().sequence == full.sequence && listing.records.back().kind == storage::RecoveryKind::pluginSnapshot, "Retention deleted last full plugin snapshot");
    const std::string state = "shared opaque state"; const auto stateHash = success(store.importPluginState(std::span(state.data(), state.size())));
    auto shared = model(); shared.plugins.emplace("shared", project::Plugin { project::PluginFormat::vst3, "effect", stateHash, {} }); shared.tracks.at("a").pluginChain = { "shared" };
    auto snapshot = record(shared).source; const auto initial = snapshot.project; const auto first = success(store.save(snapshot, {})); auto hash = first.documentHash;
    for (int i = 0; i < 24; ++i) { auto next = shared; next.name = "save " + std::to_string(i); snapshot.project = std::make_shared<const project::Project>(std::move(next)); hash = success(store.save(snapshot, hash)).documentHash; }
    const auto raw = folder.root / ".local" / "recordings"; fs::create_directory(raw); writeFile(raw / "partial.wav", "must retain");
    const auto staging = folder.root / ".local" / "staging"; const auto abandoned = staging / ("stage-" + std::string(32, 'a')); writeFile(abandoned, "abandoned"); writeFile(staging / "user-notes.txt", "keep");
    writeFile(folder.root / ".local" / "save-journal.json", "{}");
    require(std::holds_alternative<storage::StoreError>(store.collectLocalCache({ first.documentHash })) && fs::exists(abandoned), "Collector touched pending save data");
    fs::remove(folder.root / ".local" / "save-journal.json");
    const auto document = readFile(folder.root / "project.json"); const auto collected = success(store.collectLocalCache({}, { initial }));
    require(collected.files >= 5 && collected.bytes > 0 && !fs::exists(abandoned), "Collector did not reclaim owned cache");
    require(fs::exists(folder.root / ".local" / "snapshots" / (first.documentHash + ".json")) && fs::exists(folder.root / ".local" / "snapshots" / (hash + ".json")), "Collector removed protected/current snapshot");
    require(readFile(raw / "partial.wav") == "must retain" && readFile(staging / "user-notes.txt") == "keep" && readFile(folder.root / "project.json") == document, "Collector changed durable/foreign content");
    require(fs::exists(store.contentPath(storage::ContentKind::pluginState, stateHash)), "Collector removed shared plugin content");
    require(success(recovery.list()).records.size() == 17, "Cache collection changed SQLite recovery history");
}
void testMidiRecovery()
{
    Folder folder; storage::RecoveryStore recovery(folder.root); auto pending = record(); auto p = *pending.source.project; p.tracks.at("a").kind = project::TrackKind::midi;
    pending.source.project = std::make_shared<const project::Project>(std::move(p)); pending.kind = storage::RecoveryKind::midiTake;
    const unsigned char raw[] { 'M','T','h','d',0,0,0,6,0,0,0,1,3,192,'M','T','r','k',0,0,0,4,0,255,47,0 };
    pending.midi = storage::RecoveryMidi { "capture", "a", { 1920 }, { std::begin(raw), std::end(raw) } };
    const auto saved = success(recovery.save(pending)); const auto restored = success(recovery.midi(saved.sequence));
    require(restored.bytes == pending.midi->bytes && restored.position.value == 1920 && restored.trackId == "a", "MIDI recovery changed bytes or origin");
    auto invalid = pending; invalid.midi->bytes[0] = 'x'; require(std::holds_alternative<storage::StoreError>(recovery.save(invalid)), "Invalid MIDI signature accepted");
    invalid = pending; invalid.midi->trackId = "absent"; require(std::holds_alternative<storage::StoreError>(recovery.save(invalid)), "Missing MIDI track accepted");
    invalid = pending; invalid.kind = storage::RecoveryKind::modelDraft; require(std::holds_alternative<storage::StoreError>(recovery.save(invalid)), "MIDI data was mislabelled as a regular draft");
    storage::ProjectStore store(folder.root); const std::string opaque = "opaque plugin"; const auto hash = success(store.importPluginState(std::span(opaque.data(), opaque.size())));
    auto withState = *pending.source.project; withState.plugins.emplace("fx", project::Plugin { project::PluginFormat::vst3, "effect", hash, {} }); withState.tracks.at("a").pluginChain = { "fx" };
    pending.source.project = std::make_shared<const project::Project>(std::move(withState)); const auto dependent = success(recovery.save(pending));
    fs::remove(store.contentPath(storage::ContentKind::pluginState, hash));
    require(std::holds_alternative<storage::StoreError>(recovery.read(dependent.sequence)) && success(recovery.midi(dependent.sequence)).bytes == pending.midi->bytes, "Missing plugin content blocked original MIDI export or allowed incomplete project recovery");
    const auto listing = success(recovery.list()); require(listing.records.front().sequence == dependent.sequence && listing.records.front().contentIssue && listing.records.front().midi, "Missing-content MIDI row cannot be selected for original export");
}
void testAbruptTermination()
{
#ifndef _WIN32
    for (const auto stage : { storage::RecoveryStage::transactionBegun, storage::RecoveryStage::rowInserted, storage::RecoveryStage::committed }) {
        Folder folder; storage::RecoveryStore recovery(folder.root); (void)success(recovery.save(record(model("previous"))));
        const auto child = fork(); require(child >= 0, "Cannot fork abrupt-termination fixture");
        if (child == 0) {
            (void)recovery.save(record(model("next")), [stage](auto observed) { if (stage == observed) ::kill(::getpid(), SIGKILL); }); std::_Exit(91);
        }
        int status = 0; require(waitpid(child, &status, 0) == child && WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL, "Fixture did not terminate abruptly");
        const auto list = success(storage::RecoveryStore(folder.root).list());
        require(list.rejected.empty() && list.records.front().source.project->name == (stage == storage::RecoveryStage::committed ? "next" : "previous"), "SQLite WAL recovered a partial or missing committed snapshot");
    }
#endif
}
}
int main()
{
    try { require(std::string(sqlite3_libversion()) == AYOTBI_EXPECTED_SQLITE_VERSION, "Recovery linked an unexpected SQLite version"); testSnapshotsAndTakes(); testContentAndCorruption(); testRetentionAndCache(); testMidiRecovery(); testAbruptTermination(); std::cout << checks << " recovery checks passed\n"; return 0; }
    catch (const std::exception& error) { std::cerr << "Recovery check " << checks << ": " << error.what() << '\n'; return 1; }
}
