#include "PluginCatalogue.h"
#include "plugin_probe/ChildRunner.h"
#include "storage/FileIO.h"

namespace ayotbi::plugins {
namespace {
storage::StoreError error(const char* code, const juce::String& message) { return { code, message.toStdString(), {} }; }
juce::File executableDirectory()
{
    return juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
}
juce::File developmentBuildRoot()
{
#if JUCE_MAC
    return executableDirectory().getParentDirectory().getParentDirectory().getParentDirectory().getParentDirectory().getParentDirectory();
#else
    return executableDirectory().getParentDirectory().getParentDirectory();
#endif
}
juce::String buildConfiguration()
{
#if JUCE_MAC
    return executableDirectory().getParentDirectory().getParentDirectory().getParentDirectory().getFileName();
#else
    return executableDirectory().getFileName();
#endif
}
juce::File packagedPluginDirectory()
{
#if JUCE_MAC
    return executableDirectory().getParentDirectory().getChildFile("PlugIns");
#else
    return executableDirectory().getChildFile("Plugins");
#endif
}

bool validDescription(const juce::PluginDescription& description)
{
    return description.pluginFormatName == "VST3" && description.name.isNotEmpty()
        && description.fileOrIdentifier.isNotEmpty() && description.numInputChannels >= 0 && description.numInputChannels <= 64
        && description.numOutputChannels > 0 && description.numOutputChannels <= 64;
}
}

std::set<project::Id> missingVst3Instances(const project::Project& source,
    const std::map<std::string, juce::PluginDescription>& registry)
{
    std::set<project::Id> missing;
    for (const auto& [id, plugin] : source.plugins) {
        if (plugin.format != project::PluginFormat::vst3) continue;
        const auto match = registry.find(plugin.identifier);
        if (match == registry.end() || match->second.pluginFormatName != "VST3") {
            missing.insert(id);
            continue;
        }

        const auto& location = match->second.fileOrIdentifier;
        if (juce::File::isAbsolutePath(location) && !juce::File(location).exists()) missing.insert(id);
    }
    return missing;
}

std::string pluginIdentity(const juce::PluginDescription& description)
{
    return (juce::URL::addEscapeChars(description.pluginFormatName, true) + ":"
        + juce::URL::addEscapeChars(description.manufacturerName, true) + ":"
        + juce::URL::addEscapeChars(description.name, true) + ":" + juce::String::toHexString(description.uniqueId)).toStdString();
}

juce::File companionScanner()
{
#if JUCE_MAC
    const auto packaged = executableDirectory().getParentDirectory().getChildFile("Helpers/Ayotbi Plugin Probe.app/Contents/MacOS/Ayotbi Plugin Probe");
    if (packaged.existsAsFile()) return packaged;
    const auto development = developmentBuildRoot().getChildFile("AyotbiPluginProbe_artefacts").getChildFile(buildConfiguration())
        .getChildFile("Ayotbi Plugin Probe.app/Contents/MacOS/Ayotbi Plugin Probe");
#else
    const auto packaged = executableDirectory().getChildFile("Ayotbi Plugin Probe.exe");
    if (packaged.existsAsFile()) return packaged;
    const auto development = developmentBuildRoot().getChildFile("AyotbiPluginProbe_artefacts").getChildFile(buildConfiguration()).getChildFile("Ayotbi Plugin Probe.exe");
#endif
    return development.existsAsFile() ? development : juce::File {};
}

juce::File bundledSine()
{
    const auto packaged = packagedPluginDirectory().getChildFile("Ayotbi Sine.vst3");
    if (packaged.exists()) return packaged;
    const auto development = developmentBuildRoot().getChildFile("AyotbiSine_artefacts").getChildFile(buildConfiguration()).getChildFile("VST3/Ayotbi Sine.vst3");
    return development.exists() ? development : juce::File {};
}

storage::StoreResult<std::vector<juce::PluginDescription>> scanPlugin(const juce::File& candidate)
{
    const auto scanner = companionScanner();
    if (!scanner.existsAsFile()) return error("scanner_missing", juce::String::fromUTF8("플러그인 스캐너를 찾지 못했습니다. 앱과 진단 도구를 함께 빌드하거나 설치하세요."));
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("ayotbi-scan-" + juce::Uuid().toString());
    if (const auto created = folder.createDirectory(); created.failed()) return error("scanner_io", created.getErrorMessage());
    const auto output = folder.getChildFile("result.json");
    const auto child = runChildProcess({ scanner.getFullPathName(), "--worker", "--format", "VST3", "--candidate", candidate.getFullPathName(), "--result", output.getFullPathName() }, 15000);
    if (!child.started) { folder.deleteRecursively(); return error("scanner_start", juce::String::fromUTF8("플러그인 스캐너를 실행하지 못했습니다.")); }
    if (!child.stopped) return error("scanner_termination", juce::String::fromUTF8("스캐너를 종료하지 못했습니다. 남은 진단 폴더: ") + folder.getFullPathName());
    struct Cleanup { juce::File folder; ~Cleanup() { folder.deleteRecursively(); } } cleanup { folder };
    if (child.timedOut || child.exitCode != 0 || child.signal != 0)
        return error(child.timedOut ? "scanner_timeout" : "scanner_failed", juce::String::fromUTF8("플러그인 검사를 완료하지 못했습니다. 충돌·응답 없음·실행 권한을 확인하세요."));
    if (!output.existsAsFile() || output.getSize() > 8 * 1024 * 1024) return error("scanner_report", "Missing or oversized scanner report");
    juce::var report;
    if (juce::JSON::parse(output.loadFileAsString(), report).failed() || !report.isObject() || report["status"].toString() != "passed"
        || !report["plugins"].isArray() || report["plugins"].getArray()->isEmpty() || report["plugins"].getArray()->size() > 256)
        return error("scanner_report", juce::String::fromUTF8("플러그인 상태 복원 검사 또는 결과 검증에 실패했습니다."));
    std::vector<juce::PluginDescription> descriptions;
    std::set<std::string> identities;
    for (const auto& result : *report["plugins"].getArray()) {
        const auto xml = juce::XmlDocument::parse(result["descriptionXml"].toString());
        juce::PluginDescription description;
        if (result["status"].toString() != "passed" || !xml || !description.loadFromXml(*xml) || !validDescription(description)
            || !identities.insert(pluginIdentity(description)).second) return error("scanner_report", "Invalid or duplicate plugin description");
        descriptions.push_back(std::move(description));
    }
    return descriptions;
}

storage::StoreResult<std::vector<juce::PluginDescription>> loadCatalogue(const juce::File& file)
{
    if (!file.exists()) return std::vector<juce::PluginDescription> {};
    if (!file.existsAsFile() || file.getSize() > 8 * 1024 * 1024) return error("plugin_catalogue", "Plugin catalogue is not a supported regular file");
    const auto xml = juce::XmlDocument::parse(file);
    if (!xml || !xml->hasTagName("AYOTBI_PLUGINS") || xml->getIntAttribute("version") != 1)
        return error("plugin_catalogue", "Invalid plugin catalogue");
    std::vector<juce::PluginDescription> descriptions;
    std::set<std::string> identities;
    for (const auto* child : xml->getChildIterator()) {
        juce::PluginDescription description;
        if (!description.loadFromXml(*child) || !validDescription(description) || descriptions.size() >= 4096
            || !identities.insert(pluginIdentity(description)).second) return error("plugin_catalogue", "Invalid or duplicate catalogue entry");
        descriptions.push_back(std::move(description));
    }
    return descriptions;
}

storage::StoreResult<std::monostate> saveCatalogue(const juce::File& file, const std::vector<juce::PluginDescription>& scanned)
{
    try {
        const auto path = std::filesystem::u8path(file.getFullPathName().toStdString());
        storage::detail::ensureDirectory(path.parent_path());
        storage::detail::ensureDirectory(path.parent_path() / "staging");
        storage::detail::FileLock lock(path.parent_path() / "write.lock");
        auto existing = loadCatalogue(file);
        if (const auto* failure = std::get_if<storage::StoreError>(&existing)) return *failure;
        std::map<std::string, juce::PluginDescription> merged;
        for (const auto& description : std::get<std::vector<juce::PluginDescription>>(existing)) merged.emplace(pluginIdentity(description), description);
        for (const auto& description : scanned) {
            if (!validDescription(description)) return error("plugin_catalogue", "Cannot store an invalid plugin description");
            merged.insert_or_assign(pluginIdentity(description), description);
        }
        if (merged.size() > 4096) return error("plugin_catalogue", "Plugin catalogue exceeds 4096 entries");
        juce::XmlElement xml("AYOTBI_PLUGINS"); xml.setAttribute("version", 1);
        for (const auto& [identity, description] : merged) { (void)identity; xml.addChildElement(description.createXml().release()); }
        const auto text = xml.toString().toStdString();
        if (text.size() > 8 * 1024 * 1024) return error("plugin_catalogue", "Plugin catalogue exceeds 8 MiB");
        storage::detail::atomicWrite(path.parent_path() / "staging", path, text);
        return std::monostate {};
    } catch (const std::exception& failure) { return storage::StoreError { "plugin_catalogue", failure.what(), {} }; }
}

}
