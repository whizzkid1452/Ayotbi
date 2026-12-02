#include "Workspace.h"
#include "QuickPick.h"

#include <algorithm>
#include <map>

namespace ayotbi::desktop {
namespace {

juce::String tr(const char* value) { return juce::String::fromUTF8(value); }
constexpr auto libraryKey = "projectTemplateLibrary";
constexpr auto defaultKey = "defaultProjectTemplate";

struct TemplateEntry { juce::String name; bool archived = false; };
using TemplateLibrary = std::map<juce::String, TemplateEntry>;

bool validId(const juce::String& id)
{
    return id.length() == 32 && id.containsOnly("0123456789abcdef");
}

TemplateLibrary readLibrary(const juce::PropertiesFile& settings)
{
    TemplateLibrary library;
    const auto parsed = juce::JSON::parse(settings.getValue(libraryKey));
    const auto* values = parsed.getArray();
    if (!values) return library;

    for (const auto& item : *values) {
        const auto id = item.getProperty("id", {}).toString();
        const auto name = item.getProperty("name", {}).toString();
        if (validId(id) && name.isNotEmpty())
            library.try_emplace(id, TemplateEntry { name, static_cast<bool>(item.getProperty("archived", false)) });
    }

    return library;
}

void saveLibrary(juce::PropertiesFile& settings, const TemplateLibrary& library)
{
    juce::Array<juce::var> entries;
    for (const auto& [id, value] : library) {
        juce::DynamicObject::Ptr item = new juce::DynamicObject;
        item->setProperty("id", id);
        item->setProperty("name", value.name);
        item->setProperty("archived", value.archived);
        entries.add(juce::var(item.get()));
    }

    settings.setValue(libraryKey, juce::JSON::toString(juce::var(std::move(entries)), true));
    settings.saveIfNeeded();
}

std::vector<std::pair<juce::String, TemplateEntry>> sortedTemplates(const TemplateLibrary& library)
{
    std::vector<std::pair<juce::String, TemplateEntry>> result(library.begin(), library.end());
    std::ranges::stable_sort(result, [](const auto& a, const auto& b) {
        return a.second.name.compareNatural(b.second.name) < 0;
    });
    return result;
}

}

juce::File Workspace::templateFolder(const juce::String& id) const
{
    jassert(validId(id));
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile(settingsFolder).getChildFile("Templates").getChildFile(id);
}

void Workspace::createDefaultProject()
{
    auto* settings = preferences_.getUserSettings();
    const auto id = settings->getValue(defaultKey);
    const auto library = readLibrary(*settings);
    const auto active = library.find(id);
    if (active != library.end() && !active->second.archived) createFromTemplate(id);
    else controller_.createProject();
}

void Workspace::createFromTemplate(const juce::String& id)
{
    if (!validId(id)) return;

    const auto source = templateFolder(id);
    if (!source.getChildFile("project.json").existsAsFile()) {
        showStatus(tr("저장한 템플릿의 프로젝트 파일을 찾을 수 없습니다."));
        return;
    }

    const auto parent = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile(settingsFolder).getChildFile("Projects");
    if (const auto created = parent.createDirectory(); created.failed()) {
        showStatus(created.getErrorMessage());
        return;
    }

    controller_.createProjectFromTemplate(source, parent.getChildFile(juce::Uuid().toString()), DesktopController::TemplateOpen::draft);
}

void Workspace::showProjectTemplates()
{
    auto* settings = preferences_.getUserSettings();
    const auto library = readLibrary(*settings);
    const auto defaultId = settings->getValue(defaultKey);
    std::vector<QuickPickItem> items;
    items.push_back({ tr("현재 프로젝트를 템플릿으로 저장"), {}, {}, [this] { saveProjectTemplate(); } });
    items.push_back({ tr("기본 템플릿 지정"), {}, {}, [this] { chooseTemplateDefault(); } });
    items.push_back({ tr("템플릿 보관"), {}, {}, [this] { chooseTemplateArchive(true); } });
    items.push_back({ tr("보관한 템플릿 복원"), {}, {}, [this] { chooseTemplateArchive(false); } });
    items.push_back({ tr("템플릿에서 새 프로젝트 만들기"), {}, {}, {}, true });

    for (const auto& [id, entry] : sortedTemplates(library)) {
        if (entry.archived) continue;

        const bool exists = templateFolder(id).getChildFile("project.json").existsAsFile();
        items.push_back({ entry.name, id == defaultId ? tr("기본 템플릿") : juce::String {},
            exists ? juce::String {} : tr("프로젝트 파일 누락"), [this, id] { createFromTemplate(id); }, false, exists });
    }

    QuickPick::show(*this, tr("프로젝트 템플릿"), std::move(items));
}

void Workspace::saveProjectTemplate()
{
    if (controller_.busy() || controller_.editingLocked() || controller_.inputActive()) return;

    const auto safe = juce::Component::SafePointer(this);
    QuickPick::ask(*this, tr("템플릿 이름"), tr("현재 편곡과 플러그인 설정을 템플릿으로 저장합니다."), [safe](const juce::String& input) {
        if (!safe) return;

        const auto name = input.trim();
        const auto id = juce::Uuid().toString();
        const auto folder = safe->templateFolder(id);
        if (const auto created = folder.getParentDirectory().createDirectory(); created.failed()) {
            safe->showStatus(created.getErrorMessage());
            return;
        }

        safe->controller_.saveProjectTemplate(folder, storage::ProjectIdentity { id.toStdString(), name.toStdString() }, [safe, id, name] {
            if (!safe) return;

            auto* settings = safe->preferences_.getUserSettings();
            auto library = readLibrary(*settings);
            library.emplace(id, TemplateEntry { name, false });
            saveLibrary(*settings, library);
        });
    }, [safe](const juce::String& input) {
        if (!safe) return juce::String {};

        const auto name = input.trim();
        if (name.isEmpty()) return tr("템플릿 이름을 입력하세요.");

        const auto library = readLibrary(*safe->preferences_.getUserSettings());
        if (std::ranges::any_of(library, [&](const auto& entry) { return entry.second.name.equalsIgnoreCase(name); }))
            return tr("같은 이름의 템플릿이 이미 있습니다.");

        return juce::String {};
    });
}

void Workspace::chooseTemplateDefault()
{
    const auto library = readLibrary(*preferences_.getUserSettings());
    const auto defaultId = preferences_.getUserSettings()->getValue(defaultKey);
    const auto select = [this](const juce::String& id) {
        auto* settings = preferences_.getUserSettings();
        settings->setValue(defaultKey, id);
        settings->saveIfNeeded();
        showStatus(id.isEmpty() ? tr("새 프로젝트를 빈 편곡으로 엽니다.") : tr("기본 템플릿을 설정했습니다."));
    };

    std::vector<QuickPickItem> items;
    items.push_back({ tr("빈 프로젝트"), defaultId.isEmpty() ? tr("기본") : juce::String {}, {}, [select] { select({}); } });
    for (const auto& [id, entry] : sortedTemplates(library)) {
        if (!entry.archived && templateFolder(id).getChildFile("project.json").existsAsFile())
            items.push_back({ entry.name, id == defaultId ? tr("기본") : juce::String {}, {}, [select, id] { select(id); } });
    }

    QuickPick::show(*this, tr("새 프로젝트의 기본 템플릿"), std::move(items));
}

void Workspace::chooseTemplateArchive(bool archive)
{
    const auto library = readLibrary(*preferences_.getUserSettings());
    std::vector<QuickPickItem> items;
    for (const auto& [id, entry] : sortedTemplates(library)) {
        if (entry.archived == archive) continue;

        items.push_back({ entry.name, {}, {}, [this, id, archive] {
            auto* settings = preferences_.getUserSettings();
            auto current = readLibrary(*settings);
            const auto found = current.find(id);
            if (found == current.end()) return;

            found->second.archived = archive;
            if (archive && settings->getValue(defaultKey) == id) settings->removeValue(defaultKey);
            saveLibrary(*settings, current);
            showStatus(archive ? tr("템플릿을 보관했습니다.") : tr("보관한 템플릿을 복원했습니다."));
        } });
    }

    if (items.empty()) {
        showStatus(archive ? tr("보관할 템플릿이 없습니다.") : tr("복원할 템플릿이 없습니다."));
        return;
    }

    QuickPick::show(*this, archive ? tr("보관할 템플릿") : tr("복원할 템플릿"), std::move(items));
}

}
