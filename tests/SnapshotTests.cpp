#include "storage/SnapshotSave.h"

#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>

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
    fs::path path = fs::temp_directory_path() / ("ayotbi-snapshot-" + std::to_string(std::random_device {}()));
    TempDirectory() { fs::create_directory(path); }
    ~TempDirectory() { std::error_code ignored; fs::remove_all(path, ignored); }
};

std::string read(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return { std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>() };
}

Project fixture()
{
    Project document;
    document.id = "song";
    document.name = "스냅샷";
    document.plugins.emplace("fx", Plugin { PluginFormat::vst3, "test.gain", std::nullopt, { { "gain", 0.75 } } });
    document.tracks.emplace("audio", Track { "보컬", TrackKind::audio, 0, 0, false, false, { "fx" } });
    document.trackOrder = { "audio" };
    document.routes.emplace("out", Route { "audio" });
    return document;
}

class Source final : public PluginSnapshotSource {
public:
    explicit Source(const Editor& editor)
    {
        const auto snapshot = editor.snapshot();
        current = { { snapshot.project->id, snapshot.generation, snapshot.revision }, true };
        for (const auto& [id, plugin] : snapshot.project->plugins)
            states.emplace(id, CapturedPluginState { plugin.format, plugin.identifier, { 'a', '\0', 'b' }, { { "gain", 0.25 } } });
    }

    SnapshotRuntime runtime() const override { return current; }
    PluginSavePolicy savePolicy(const Id& id) const override
    {
        return unavailable.contains(id) ? PluginSavePolicy::preserveModelState : policy;
    }
    StoreResult<CapturedPluginState> capture(const Id& id) override
    {
        ++calls;
        if (onCapture) onCapture();
        if (throws) throw std::runtime_error("Plugin capture exception");
        if (error) return *error;
        return states.at(id);
    }

    std::set<Id> unavailable;
    SnapshotRuntime current;
    PluginSavePolicy policy = PluginSavePolicy::stoppedOnly;
    std::map<Id, CapturedPluginState> states;
    std::optional<StoreError> error;
    std::function<void()> onCapture;
    bool throws = false;
    int calls = 0;
};

void rename(Editor& editor, const std::string& requestId, const std::string& name)
{
    require(editor.execute({ requestId, editor.snapshot().generation, editor.snapshot().revision,
        Apply { { SetSettings { name } } }, 1 }).accepted, "Fixture edit succeeds");
}

void testCompleteSnapshotAndHistory()
{
    TempDirectory directory;
    ProjectStore store(directory.path);
    Editor editor(fixture(), "activation-a");
    rename(editor, "rename", "다른 이름");
    require(editor.execute({ "undo", "activation-a", 1, Undo {}, 1 }).accepted, "Prepare redo history");
    const auto before = editor.snapshot();
    Source source(editor);
    const auto captured = success(captureProjectSnapshot(editor, source));
    const auto saved = success(saveProjectSnapshot(captured, editor.snapshot(), store, std::nullopt));
    const auto loaded = success(store.load());
    const auto& plugin = loaded.project.plugins.at("fx");

    require(plugin.stateHash.has_value(), "Published document references full plugin state");
    require(read(store.contentPath(ContentKind::pluginState, *plugin.stateHash)) == std::string("a\0b", 3), "Binary state preserves zero bytes");
    require(plugin.parameters.at("gain") == 0.25, "Cache and full state come from the same capture");
    require(editor.snapshot().project == before.project && editor.snapshot().revision == before.revision,
        "Save does not replace the model or bump revision");
    require(!editor.snapshot().project->plugins.at("fx").stateHash, "Save references are confined to the persisted snapshot");
    require(!editor.canUndo() && editor.canRedo(), "Save preserves redo history");
    require(saved.matches(editor.snapshot()), "Save completion matches its source revision");
    require(loaded.documentHash == saved.documentHash, "Published hash matches reopened document");
    require(success(saveProjectSnapshot(captured, editor.snapshot(), store, saved.documentHash)).documentHash == saved.documentHash,
        "Identical capture saves deterministically");

    rename(editor, "later", "후속 편집");
    require(!saved.matches(editor.snapshot()), "A completed old save cannot mark newer edits clean");
    const auto bytesBefore = read(directory.path / "project.json");
    expectError(saveProjectSnapshot(captured, editor.snapshot(), store, saved.documentHash), "stale_snapshot");
    require(read(directory.path / "project.json") == bytesBefore, "Late capture cannot replace the document");
    Editor reopened(loaded.project, "activation-b");
    expectError(saveProjectSnapshot(captured, reopened.snapshot(), store, saved.documentHash), "stale_snapshot");
    require(!saved.matches(reopened.snapshot()), "Save completion cannot target another activation");
}

void testInstalledAndMissingPlugins()
{
    TempDirectory directory;
    ProjectStore store(directory.path);
    auto project = fixture();
    auto missing = project.plugins.at("fx");
    missing.identifier = "collaborator.delay";
    missing.stateHash = success(store.importPluginState(std::string_view("x\0y", 3)));
    missing.parameterOverrides["gain"] = 0.5;
    project.plugins.emplace("delay", missing);
    project.tracks.at("audio").pluginChain.push_back("delay");
    Editor editor(project, "away");
    Source source(editor);
    source.unavailable.insert("delay");
    auto captured = success(captureProjectSnapshot(editor, source));
    require(source.calls == 1 && captured.plugins.contains("fx") && captured.preservedPlugins == source.unavailable,
        "Only installed plugins must be queried at save");
    success(saveProjectSnapshot(captured, editor.snapshot(), store, std::nullopt));
    const auto loaded = success(store.load());
    require(loaded.project.plugins.at("delay") == missing && loaded.project.plugins.at("fx").parameters.at("gain") == 0.25,
        "Saving installed plugin changes must preserve the absent device exactly");
    require(read(store.contentPath(ContentKind::pluginState, *missing.stateHash)) == std::string("x\0y", 3),
        "Missing plugin's binary snapshot changed");
    captured.preservedPlugins = { "fx" };
    expectError(saveProjectSnapshot(captured, editor.snapshot(), store, loaded.documentHash), "incomplete_plugin_snapshot");
}

void testCaptureBoundaries()
{
    Editor editor(fixture(), "activation-a");
    Source source(editor);
    source.current.identity.revision = 99;
    expectError(captureProjectSnapshot(editor, source), "runtime_snapshot_mismatch");
    require(source.calls == 0, "Wrong runtime never collects plugin state");
    source = Source(editor);
    source.current.identity.generation = "another-activation";
    expectError(captureProjectSnapshot(editor, source), "runtime_snapshot_mismatch");

    source = Source(editor);
    source.current.transportStopped = false;
    expectError(captureProjectSnapshot(editor, source), "transport_not_stopped");
    require(source.calls == 0, "Stop-only plugin is not called during playback or recording");
    source.policy = PluginSavePolicy::whileRunning;
    success(captureProjectSnapshot(editor, source));
    require(source.calls == 1, "Explicit running-safe policy permits capture");

    source = Source(editor);
    source.onCapture = [&] { source.current.transportStopped = false; };
    expectError(captureProjectSnapshot(editor, source), "transport_not_stopped");
    source = Source(editor);
    source.onCapture = [&] { ++source.current.identity.revision; };
    expectError(captureProjectSnapshot(editor, source), "runtime_snapshot_mismatch");
    source = Source(editor);
    source.onCapture = [&] { rename(editor, "during-capture", "새 편집"); };
    expectError(captureProjectSnapshot(editor, source), "stale_snapshot");
}

void testInvalidOrFailedCaptures()
{
    Editor editor(fixture(), "activation-a");
    Source source(editor);
    source.states.at("fx").identifier = "different.plugin";
    expectError(captureProjectSnapshot(editor, source), "plugin_identity_mismatch");
    source = Source(editor);
    source.states.at("fx").format = PluginFormat::audioUnit;
    expectError(captureProjectSnapshot(editor, source), "plugin_identity_mismatch");
    source = Source(editor);
    source.states.at("fx").parameters["gain"] = std::numeric_limits<double>::quiet_NaN();
    expectError(captureProjectSnapshot(editor, source), "invalid_plugin_parameter");
    source = Source(editor);
    source.error = StoreError { "fixture_capture_failure", "Capture failed", {} };
    expectError(captureProjectSnapshot(editor, source), "fixture_capture_failure");
    source.error.reset(); source.throws = true;
    expectError(captureProjectSnapshot(editor, source), "plugin_capture_failed");
    source = Source(editor);
    source.states.at("fx").bytes.resize(64 * 1024 * 1024 + 1);
    expectError(captureProjectSnapshot(editor, source), "plugin_state_too_large");
}

void testIncompleteAndConcurrentSave()
{
    TempDirectory directory;
    ProjectStore store(directory.path);
    Editor editor(fixture(), "activation-a");
    Source source(editor);
    auto captured = success(captureProjectSnapshot(editor, source));
    auto incomplete = captured;
    incomplete.plugins.clear();
    expectError(saveProjectSnapshot(incomplete, editor.snapshot(), store, std::nullopt), "incomplete_plugin_snapshot");
    require(!fs::exists(directory.path / "project.json"), "Incomplete capture publishes nothing");

    const auto saved = success(saveProjectSnapshot(captured, editor.snapshot(), store, std::nullopt));
    const auto loaded = success(store.load());
    auto other = loaded.project; other.name = "외부 저장";
    const auto otherSave = success(store.save({ std::make_shared<const Project>(other), "external", 1 }, saved.documentHash));
    expectError(saveProjectSnapshot(captured, editor.snapshot(), store, saved.documentHash), "stale_document");
    require(success(store.load()).documentHash == otherSave.documentHash, "External save is not overwritten");

    const auto hash = *loaded.project.plugins.at("fx").stateHash;
    {
        std::ofstream out(store.contentPath(ContentKind::pluginState, hash), std::ios::binary);
        out << "corrupt";
    }
    expectError(store.importPluginState(captured.plugins.at("fx").bytes), "content_hash_mismatch");
    require(read(store.contentPath(ContentKind::pluginState, hash)) == "corrupt", "Corrupt immutable state is not replaced");
}

void testEmptyStatesAndProjects()
{
    TempDirectory directory;
    ProjectStore store(directory.path / "with-plugin");
    Editor editor(fixture(), "activation-a");
    Source source(editor); source.states.at("fx").bytes.clear();
    const auto captured = success(captureProjectSnapshot(editor, source));
    success(saveProjectSnapshot(captured, editor.snapshot(), store, std::nullopt));
    const auto loaded = success(store.load());
    require(*loaded.project.plugins.at("fx").stateHash == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
        "Empty plugin state is a valid complete state");

    Project empty; empty.id = "empty"; empty.name = "빈 곡";
    Editor noPlugins(empty, "activation-empty");
    Source noPluginSource(noPlugins);
    ProjectStore emptyStore(directory.path / "empty");
    const auto noPluginCapture = success(captureProjectSnapshot(noPlugins, noPluginSource));
    success(saveProjectSnapshot(noPluginCapture, noPlugins.snapshot(), emptyStore, std::nullopt));
    require(success(emptyStore.load()).project == empty, "Plugin-free project uses the same snapshot path");
}
}

int main()
{
    try {
        testCompleteSnapshotAndHistory();
        testInstalledAndMissingPlugins();
        testCaptureBoundaries();
        testInvalidOrFailedCaptures();
        testIncompleteAndConcurrentSave();
        testEmptyStatesAndProjects();
        std::cout << checks << " snapshot checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Snapshot test failed: " << error.what() << '\n';
        return 1;
    }
}
