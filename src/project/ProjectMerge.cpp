#include "ProjectDiff.h"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <iterator>
#include <set>

namespace ayotbi::project {
namespace {

using Json = nlohmann::json;

struct Sides {
    const Json* base;
    const Json* left;
    const Json* right;
};

struct RootGroup {
    std::string field, reason;
    std::vector<std::string> related;
};

const Json* member(const Json* object, const std::string& field)
{
    if (!object) return nullptr;
    const auto found = object->find(field);
    return found == object->end() ? nullptr : &*found;
}

Sides children(const Sides& objects, const std::string& field)
{
    return { member(objects.base, field), member(objects.left, field), member(objects.right, field) };
}

bool equal(const Json* left, const Json* right)
{
    return left && right ? *left == *right : left == right;
}

std::string escape(const std::string& key)
{
    std::string result;
    for (const auto c : key) {
        if (c == '~') result += "~0";
        else if (c == '/') result += "~1";
        else result += c;
    }
    return result;
}

std::optional<Json> copy(const Json* value)
{
    return value ? std::optional(*value) : std::nullopt;
}

MergeValue describe(const std::string& path, const Sides& values)
{
    const auto text = [](const Json* value) { return value ? std::optional(value->dump()) : std::nullopt; };
    return { path, text(values.base), text(values.left), text(values.right) };
}

std::optional<Json> serialise(const Project& project, const char* side, ValidationIssues& issues)
{
    auto result = writeProjectJson(project);
    if (const auto* errors = std::get_if<ValidationIssues>(&result)) {
        for (auto error : *errors) {
            error.path = std::string(side) + "/" + error.path;
            issues.push_back(std::move(error));
        }
        return std::nullopt;
    }
    return Json::parse(std::get<std::string>(result));
}

template<std::size_t Size> bool fieldsEqual(const Json& a, const Json& b, const std::array<const char*, Size>& fields)
{
    return std::all_of(fields.begin(), fields.end(), [&](const auto* field) { return equal(member(&a, field), member(&b, field)); });
}

std::optional<RootGroup> timeGroup(const Sides& values)
{
    constexpr std::array timeFields { "ticksPerQuarter", "sampleRateHz", "tempoMap", "timeSignatures" };
    constexpr std::array scaleFields { "ticksPerQuarter", "sampleRateHz" };
    constexpr std::array mapFields { "tempoMap", "timeSignatures" };
    constexpr std::array timelineFields { "audioClips", "midiClips", "patterns", "automation", "markers", "takeGroups" };

    const auto& base = *values.base;
    const auto& left = *values.left;
    const auto& right = *values.right;
    if (fieldsEqual(left, right, timeFields)) return std::nullopt;

    const bool leftTime = !fieldsEqual(base, left, timeFields);
    const bool rightTime = !fieldsEqual(base, right, timeFields);
    const bool leftTimeline = !fieldsEqual(base, left, timelineFields);
    const bool rightTimeline = !fieldsEqual(base, right, timelineFields);
    const bool scaleAndMap = (!fieldsEqual(base, left, scaleFields) && !fieldsEqual(base, right, mapFields))
        || (!fieldsEqual(base, right, scaleFields) && !fieldsEqual(base, left, mapFields));
    if (!(leftTime && rightTimeline) && !(rightTime && leftTimeline) && !scaleAndMap) return std::nullopt;

    RootGroup group { {}, "time_context", {} };
    for (const auto* field : timeFields) {
        const auto value = children(values, field);
        if (equal(value.base, value.left) && equal(value.base, value.right)) continue;

        if (group.field.empty()) group.field = field;
        else group.related.emplace_back(field);
    }
    for (const auto* field : timelineFields) {
        const auto value = children(values, field);
        if ((leftTime && !equal(value.base, value.right)) || (rightTime && !equal(value.base, value.left)))
            group.related.emplace_back(field);
    }
    return group;
}

std::set<Id> endpoints(const Json* route)
{
    if (!route) return {};

    std::set<Id> result { route->at("sourceTrackId").get<Id>() };
    const auto& destination = route->at("destinationTrackId");
    if (destination.is_string()) result.insert(destination.get<Id>());
    return result;
}

struct RouteFootprint {
    std::set<Id> touched, topology;
};

RouteFootprint routeFootprint(const Sides& routes, bool left)
{
    constexpr std::array topologyFields { "sourceTrackId", "destinationTrackId", "kind", "preFader" };
    const auto* side = left ? routes.left : routes.right;
    std::set<std::string> ids;
    for (const auto* document : { routes.base, side })
        for (const auto& entry : document->items()) ids.insert(entry.key());

    RouteFootprint result;
    for (const auto& id : ids) {
        const auto values = children(routes, id);
        const auto* branch = left ? values.left : values.right;
        if (equal(values.base, branch) || equal(values.left, values.right)) continue;

        auto tracks = endpoints(values.base);
        tracks.merge(endpoints(branch));
        result.touched.insert(tracks.begin(), tracks.end());
        if (!values.base || !branch || !fieldsEqual(*values.base, *branch, topologyFields))
            result.topology.insert(tracks.begin(), tracks.end());
    }
    return result;
}

bool intersects(const std::set<Id>& a, const std::set<Id>& b)
{
    return std::any_of(a.begin(), a.end(), [&](const auto& id) { return b.contains(id); });
}

bool routingContext(const Sides& roots)
{
    const auto routes = children(roots, "routes");
    if (equal(routes.base, routes.left) || equal(routes.base, routes.right) || equal(routes.left, routes.right)) return false;

    const auto left = routeFootprint(routes, true), right = routeFootprint(routes, false);
    return intersects(left.topology, right.touched) || intersects(right.topology, left.touched);
}

bool directObject(const std::string& path, std::string_view prefix)
{
    return path.starts_with(prefix) && path.size() > prefix.size() && path.find('/', prefix.size()) == std::string::npos;
}

std::optional<std::string> objectPolicy(const std::string& path, const Sides& values)
{
    const auto& base = *values.base;
    const auto& left = *values.left;
    const auto& right = *values.right;
    const auto changes = [&](const auto& fields) { return !fieldsEqual(left, right, fields)
        && (!fieldsEqual(base, left, fields) || !fieldsEqual(base, right, fields)); };

    if (directObject(path, "/plugins/")) {
        constexpr std::array identity { "identifier", "format" };
        if (changes(identity)) return "opaque_plugin_state";

        constexpr std::array snapshot { "identifier", "format", "stateHash", "parameters", "parameterOverrides" };
        if (changes(std::array { "stateHash" }) && !fieldsEqual(base, left, snapshot) && !fieldsEqual(base, right, snapshot))
            return "opaque_plugin_state";
    }

    if (directObject(path, "/automation/") && changes(std::array { "target", "targetId", "parameterId" }))
        return "automation_target";
    if (directObject(path, "/patterns/") && changes(std::array { "lengthTicks" }))
        return "pattern_length_context";
    if (directObject(path, "/assets/")) return "asset_metadata";

    if (directObject(path, "/audioClips/")) {
        constexpr std::array source { "assetHash" };
        constexpr std::array window { "sourceOffsetSamples", "sourceLengthSamples", "fadeInSamples", "fadeOutSamples",
            "sourceBpm", "transposeSemitones", "loop", "warp" };
        if (changes(source) && ((!fieldsEqual(base, left, source) && !fieldsEqual(base, right, window))
            || (!fieldsEqual(base, right, source) && !fieldsEqual(base, left, window)))) return "audio_source_context";
    }
    if (directObject(path, "/midiClips/")) {
        constexpr std::array source { "patternId" };
        constexpr std::array window { "sourceOffsetTicks", "lengthTicks", "loop" };
        if (changes(source) && ((!fieldsEqual(base, left, source) && !fieldsEqual(base, right, window))
            || (!fieldsEqual(base, right, source) && !fieldsEqual(base, left, window)))) return "midi_source_context";
    }
    return std::nullopt;
}

bool orderPath(const std::string& path)
{
    constexpr std::string_view suffix = "/pluginChain";
    return path == "/trackOrder" || (path.ends_with(suffix) && directObject(path.substr(0, path.size() - suffix.size()), "/tracks/"));
}

std::vector<Id> retain(const std::vector<Id>& order, const std::set<Id>& members)
{
    std::vector<Id> result;
    for (const auto& id : order) if (members.contains(id)) result.push_back(id);
    return result;
}

struct OrderResult {
    std::set<Id> members;
    std::optional<std::vector<Id>> order;
};

OrderResult mergeOrder(const Sides& values)
{
    const auto base = values.base->get<std::vector<Id>>(), left = values.left->get<std::vector<Id>>(), right = values.right->get<std::vector<Id>>();
    const std::set<Id> baseIds(base.begin(), base.end()), leftIds(left.begin(), left.end()), rightIds(right.begin(), right.end());
    std::set<Id> anchors;
    for (const auto& id : base) if (leftIds.contains(id) && rightIds.contains(id)) anchors.insert(id);

    OrderResult result { anchors, {} };
    for (const auto* order : { &left, &right })
        for (const auto& id : *order) if (!baseIds.contains(id)) result.members.insert(id);

    const auto baseAnchors = retain(base, anchors), leftAnchors = retain(left, anchors), rightAnchors = retain(right, anchors);
    if (leftAnchors != baseAnchors && rightAnchors != baseAnchors && leftAnchors != rightAnchors) return result;
    // An explicit reorder of a now deleted anchor needs a decision as well.
    const auto leftOriginals = retain(left, baseIds), rightOriginals = retain(right, baseIds);
    if ((leftOriginals.size() < base.size() && rightOriginals != retain(base, rightIds))
        || (rightOriginals.size() < base.size() && leftOriginals != retain(base, leftIds))) return result;

    const auto& anchorOrder = leftAnchors == baseAnchors ? rightAnchors : leftAnchors;
    std::map<Id, std::set<Id>> edges;
    std::map<Id, std::size_t> indegree;
    for (const auto& id : result.members) indegree.emplace(id, 0);
    const auto add = [&](const Id& from, const Id& to) {
        if (edges[from].insert(to).second) ++indegree.at(to);
    };
    for (std::size_t i = 1; i < anchorOrder.size(); ++i) add(anchorOrder[i - 1], anchorOrder[i]);
    for (const auto* side : { &left, &right }) {
        const auto order = retain(*side, result.members);
        for (std::size_t i = 1; i < order.size(); ++i)
            if (!baseIds.contains(order[i - 1]) || !baseIds.contains(order[i])) add(order[i - 1], order[i]);
    }

    std::set<Id> ready;
    for (const auto& [id, degree] : indegree) if (degree == 0) ready.insert(id);
    std::vector<Id> order;
    while (ready.size() == 1) {
        const auto id = *ready.begin();
        ready.erase(ready.begin());
        order.push_back(id);
        for (const auto& next : edges[id]) if (--indegree.at(next) == 0) ready.insert(next);
    }
    if (order.size() == result.members.size()) result.order = std::move(order);
    return result;
}

class Merge {
public:
    explicit Merge(ProjectMergeResult& result, const std::vector<MergeResolution>& resolutions) : result_(result)
    {
        for (const auto& resolution : resolutions) {
            if (!resolutions_.emplace(resolution.path, &resolution).second)
                result_.issues.push_back({ resolution.path, "duplicate_resolution", "Resolve each conflict once" });
        }
    }

    void run(const Sides& values)
    {
        if (!result_.issues.empty()) return;

        Json merged = Json::object();
        std::set<std::string> grouped;
        if (const auto group = timeGroup(values)) applyGroup(*group, values, grouped, merged);
        if (routingContext(values)) applyGroup({ "routes", "routing_context", {} }, values, grouped, merged);
        for (const auto& key : objectKeys(values)) {
            if (grouped.contains(key)) continue;

            if (auto value = node("/" + escape(key), children(values, key))) merged[key] = std::move(*value);
        }

        if (result_.conflicts.empty() && result_.issues.empty()) validateCandidate(merged, values);

        for (const auto& [path, resolution] : resolutions_) {
            (void) resolution;
            if (!used_.contains(path)) result_.issues.push_back({ path, "resolution_not_found", "The resolution does not match a current conflict" });
        }
        if (!result_.issues.empty() || !result_.conflicts.empty()) result_.project.reset();
    }

private:
    void validateCandidate(const Json& merged, const Sides& values)
    {
        auto parsed = readProjectJson(merged.dump());
        if (std::holds_alternative<ValidationIssues>(parsed)) {
            const auto alternative = conflict("", "integrity", values);
            if (alternative && result_.issues.empty()) parsed = readProjectJson(alternative->dump());
        }

        if (auto* model = std::get_if<Project>(&parsed)) result_.project = std::move(*model);
        else {
            auto& errors = std::get<ValidationIssues>(parsed);
            result_.issues.insert(result_.issues.end(), std::make_move_iterator(errors.begin()), std::make_move_iterator(errors.end()));
        }
    }

    const MergeResolution* resolution(const std::string& path)
    {
        const auto found = resolutions_.find(path);
        if (found == resolutions_.end()) return nullptr;

        used_.insert(path);
        return found->second;
    }

    static const Json* select(const Sides& values, MergeSide side)
    {
        switch (side) {
        case MergeSide::base: return values.base;
        case MergeSide::left: return values.left;
        case MergeSide::right: return values.right;
        }
        throw std::invalid_argument("Unknown merge side");
    }

    void applyGroup(const RootGroup& group, const Sides& values, std::set<std::string>& grouped, Json& merged)
    {
        const auto path = "/" + group.field;
        const auto primary = children(values, group.field);
        grouped.insert(group.field);
        grouped.insert(group.related.begin(), group.related.end());

        if (const auto* selected = resolution(path)) {
            const auto* side = std::get_if<MergeSide>(&selected->selection);
            if (!side) {
                result_.issues.push_back({ path, "resolution_kind", "This group requires a base, left or right choice" });
                return;
            }
            const auto* chosen = select(values, *side);
            merged[group.field] = chosen->at(group.field);
            for (const auto& field : group.related) merged[field] = chosen->at(field);
            return;
        }

        MergeConflict conflict { describe(path, primary), group.reason, {}, {} };
        for (const auto& field : group.related) conflict.related.push_back(describe("/" + field, children(values, field)));
        result_.conflicts.push_back(std::move(conflict));
    }

    std::optional<Json> conflict(const std::string& path, std::string reason, const Sides& values, const std::set<Id>* orderMembers = nullptr)
    {
        if (const auto* selected = resolution(path)) {
            if (const auto* side = std::get_if<MergeSide>(&selected->selection)) {
                const auto* value = select(values, *side);
                if (!orderMembers) return copy(value);

                const auto order = value->get<std::vector<Id>>();
                if (validOrder(order, *orderMembers)) return *value;
            } else if (orderMembers) {
                const auto& order = std::get<std::vector<Id>>(selected->selection);
                if (validOrder(order, *orderMembers)) return Json(order);
            } else {
                result_.issues.push_back({ path, "resolution_kind", "A custom order applies only to order conflicts" });
                return std::nullopt;
            }

            result_.issues.push_back({ path, "resolution_order_members", "The chosen order must contain every merged member exactly once" });
        }

        MergeConflict entry { describe(path, values), std::move(reason), {}, {} };
        if (orderMembers) entry.requiredOrder.assign(orderMembers->begin(), orderMembers->end());
        result_.conflicts.push_back(std::move(entry));
        return std::nullopt;
    }

    static bool validOrder(const std::vector<Id>& order, const std::set<Id>& members)
    {
        return order.size() == members.size() && std::set<Id>(order.begin(), order.end()) == members;
    }

    static std::set<std::string> objectKeys(const Sides& values)
    {
        std::set<std::string> keys;
        for (const auto* side : { values.base, values.left, values.right })
            if (side) for (const auto& entry : side->items()) keys.insert(entry.key());
        return keys;
    }

    Json object(const std::string& path, const Sides& values)
    {
        Json result = Json::object();
        for (const auto& key : objectKeys(values))
            if (auto value = node(path + "/" + escape(key), children(values, key))) result[key] = std::move(*value);
        return result;
    }

    Json timeMap(const std::string& path, const Sides& values)
    {
        const auto index = [](const Json& entries) {
            auto result = Json::object();
            for (const auto& entry : entries) result[entry.at("id").get<Id>()] = entry;
            return result;
        };
        const auto b = index(*values.base), l = index(*values.left), r = index(*values.right);
        auto indexed = object(path, { &b, &l, &r });

        auto result = Json::array();
        for (auto& entry : indexed) {
            // A conflicting entry is not a publishable point until resolved.
            if (entry.contains("positionTicks")) result.push_back(std::move(entry));
        }
        std::stable_sort(result.begin(), result.end(), [](const Json& a, const Json& b) {
            return a.at("positionTicks").get<std::int64_t>() < b.at("positionTicks").get<std::int64_t>();
        });
        return result;
    }

    std::optional<Json> node(const std::string& path, const Sides& values)
    {
        if (path == "/schemaVersion")
            return std::max({ values.base->get<int>(), values.left->get<int>(), values.right->get<int>() });
        if (equal(values.left, values.right)) return copy(values.left);
        if (equal(values.base, values.left)) return copy(values.right);
        if (equal(values.base, values.right)) return copy(values.left);

        constexpr std::string_view pads = "/drumPads";
        const auto kit = path.rfind(pads);
        const bool drumKit = kit != std::string::npos && directObject(path.substr(0, kit), "/tracks/");
        if (drumKit && path.size() > kit + pads.size() && path[kit + pads.size()] == '/')
            return conflict(path, "drum_pad_assignment", values);

        constexpr std::string_view controls = "/controls";
        if (path == "/markers" || path == "/takeGroups" || path == "/trackFolders" || (drumKit && path.ends_with(pads))
            || (path.ends_with(controls) && directObject(path.substr(0, path.size() - controls.size()), "/patterns/"))) {
            const auto empty = Json::object();
            return object(path, { values.base ? values.base : &empty,
                values.left ? values.left : &empty, values.right ? values.right : &empty });
        }

        if (values.base && values.left && values.right) {
            if (path == "/tempoMap" || path == "/timeSignatures") return timeMap(path, values);
            if (orderPath(path)) {
                auto ordered = mergeOrder(values);
                if (ordered.order) return Json(std::move(*ordered.order));
                return conflict(path, "order_context", values, &ordered.members);
            }

            // Root and scale describe one musical key.
            if (path != "/musicalKey" && values.base->is_object() && values.left->is_object() && values.right->is_object()) {
                if (const auto policy = objectPolicy(path, values)) return conflict(path, *policy, values);
                return object(path, values);
            }
        }

        const auto* reason = !values.base ? "concurrent_add" : !values.left || !values.right ? "delete_modify" : "same_property";
        return conflict(path, reason, values);
    }

    ProjectMergeResult& result_;
    std::map<std::string, const MergeResolution*> resolutions_;
    std::set<std::string> used_;
};

}

ProjectMergeResult mergeProjects(const Project& base, const Project& left, const Project& right, const std::vector<MergeResolution>& resolutions)
{
    ProjectMergeResult result;
    const auto b = serialise(base, "base", result.issues), l = serialise(left, "left", result.issues), r = serialise(right, "right", result.issues);
    if (!result.issues.empty()) return result;
    if (base.id != left.id || base.id != right.id) {
        result.issues.push_back({ "id", "project_identity_mismatch", "Three-way merge requires the same stable project ID" });
        return result;
    }

    Merge(result, resolutions).run({ &*b, &*l, &*r });
    return result;
}

}
