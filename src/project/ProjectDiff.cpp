#include "ProjectDiff.h"

#include <nlohmann/json.hpp>

#include <set>

namespace ayotbi::project {
namespace {
using Json = nlohmann::json;
std::optional<std::string> valueText(const Json* value)
{
    if (!value) return std::nullopt;
    return value->dump();
}
std::string escape(const std::string& key)
{
    std::string encoded;
    for (char c : key) {
        if (c == '~') encoded += "~0";
        else if (c == '/') encoded += "~1";
        else encoded += c;
    }
    return encoded;
}
const Json* child(const Json* object, const std::string& key)
{
    if (!object || !object->is_object()) return nullptr;
    const auto found = object->find(key);
    return found == object->end() ? nullptr : &*found;
}
bool equal(const Json* a, const Json* b)
{
    return (!a && !b) || (a && b && *a == *b);
}
std::set<std::string> keys(std::initializer_list<const Json*> objects)
{
    std::set<std::string> result;
    for (const auto* object : objects)
        if (object && object->is_object())
            for (const auto& [key, value] : object->items()) { (void)value; result.insert(key); }
    return result;
}
void diff(const std::string& path, const Json* before, const Json* after, std::vector<Difference>& changes)
{
    if (equal(before, after)) return;
    if (before && after && before->is_object() && after->is_object()) {
        for (const auto& key : keys({ before, after })) diff(path + "/" + escape(key), child(before, key), child(after, key), changes);
    } else {
        changes.push_back({ path, valueText(before), valueText(after) });
    }
}
std::optional<Json> serialise(const Project& project, const std::string& prefix, ValidationIssues& issues)
{
    auto result = writeProjectJson(project);
    if (auto* errors = std::get_if<ValidationIssues>(&result)) {
        for (auto issue : *errors) { issue.path = prefix + "/" + issue.path; issues.push_back(std::move(issue)); }
        return std::nullopt;
    }
    return Json::parse(std::get<std::string>(result));
}
}

ProjectDiffResult diffProjects(const Project& before, const Project& after)
{
    ValidationIssues issues;
    const auto a = serialise(before, "before", issues);
    const auto b = serialise(after, "after", issues);
    if (!issues.empty()) return issues;
    if (before.id != after.id) return ValidationIssues { { "id", "project_identity_mismatch", "Projects must have the same stable ID" } };
    std::vector<Difference> changes;
    diff("", &*a, &*b, changes);
    return changes;
}

}
