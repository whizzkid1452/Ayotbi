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
std::optional<Json> merge(const std::string& path, const Json* base, const Json* left, const Json* right,
                          std::vector<MergeConflict>& conflicts)
{
    const auto copy = [](const Json* value) -> std::optional<Json> { if (value) return *value; return std::nullopt; };
    if (equal(left, right)) return copy(left);
    if (equal(base, left)) return copy(right);
    if (equal(base, right)) return copy(left);
    if (base && left && right && base->is_object() && left->is_object() && right->is_object()) {
        Json result = Json::object();
        for (const auto& key : keys({ base, left, right }))
            if (auto value = merge(path + "/" + escape(key), child(base, key), child(left, key), child(right, key), conflicts))
                result[key] = std::move(*value);
        return result;
    }
    conflicts.push_back({ path, !base ? "concurrent_add" : !left || !right ? "delete_modify" : "same_property",
                          valueText(base), valueText(left), valueText(right) });
    return std::nullopt;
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

ProjectMergeResult mergeProjects(const Project& base, const Project& left, const Project& right)
{
    ProjectMergeResult result;
    const auto b = serialise(base, "base", result.issues);
    const auto l = serialise(left, "left", result.issues);
    const auto r = serialise(right, "right", result.issues);
    if (!result.issues.empty()) return result;
    if (base.id != left.id || base.id != right.id) {
        result.issues.push_back({ "id", "project_identity_mismatch", "Three-way merge requires the same stable project ID" });
        return result;
    }
    // Until musical dependency policies are complete, refuse simultaneous changes
    // involving a timebase or two routing graphs even when JSON keys are disjoint.
    if (*l != *b && *r != *b && *l != *r) {
        for (const auto* field : { "ticksPerQuarter", "sampleRateHz", "tempoMap", "timeSignatures" })
            if (b->at(field) != l->at(field) || b->at(field) != r->at(field))
                result.conflicts.push_back({ std::string("/") + field, "time_context",
                    valueText(&b->at(field)), valueText(&l->at(field)), valueText(&r->at(field)) });
        if (b->at("routes") != l->at("routes") && b->at("routes") != r->at("routes") && l->at("routes") != r->at("routes"))
            result.conflicts.push_back({ "/routes", "routing_context", valueText(&b->at("routes")), valueText(&l->at("routes")), valueText(&r->at("routes")) });
        for (const auto& [id, plugin] : base.plugins) {
            const auto a = left.plugins.find(id), c = right.plugins.find(id);
            if (a != left.plugins.end() && c != right.plugins.end() && plugin != a->second && plugin != c->second
                && a->second != c->second && (plugin.stateHash != a->second.stateHash || plugin.stateHash != c->second.stateHash
                    || plugin.identifier != a->second.identifier || plugin.identifier != c->second.identifier
                    || plugin.format != a->second.format || plugin.format != c->second.format))
                result.conflicts.push_back({ "/plugins/" + escape(id), "opaque_plugin_state", valueText(&b->at("plugins").at(id)),
                    valueText(&l->at("plugins").at(id)), valueText(&r->at("plugins").at(id)) });
        }
    }
    if (!result.conflicts.empty()) return result;
    const auto merged = merge("", &*b, &*l, &*r, result.conflicts);
    if (!result.conflicts.empty() || !merged) return result;
    auto parsed = readProjectJson(merged->dump());
    if (auto* issues = std::get_if<ValidationIssues>(&parsed)) result.issues = std::move(*issues);
    else result.project = std::get<Project>(std::move(parsed));
    return result;
}
}
