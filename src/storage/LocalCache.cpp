#include "ProjectStore.h"
#include "FileIO.h"
#include "project/ProjectJson.h"

#include <picosha2.h>
#include <algorithm>

namespace ayotbi::storage {
namespace {
namespace fs = std::filesystem;
bool hashName(const std::string& name)
{ return name.size() == 64 && name.find_first_not_of("0123456789abcdef") == std::string::npos; }
bool stageName(const std::string& name)
{ return name.size() == 38 && name.starts_with("stage-") && name.substr(6).find_first_not_of("0123456789abcdef") == std::string::npos; }
std::string hashText(const std::string& text) { return picosha2::hash256_hex_string(text.begin(), text.end()); }
}

StoreResult<CacheCollection> ProjectStore::collectLocalCache(const std::set<std::string>& protectedSnapshots,
    const std::vector<std::shared_ptr<const project::Project>>& protectedProjects)
{
    try {
        prepare(); detail::FileLock lock(root_ / ".local" / "write.lock");
        const auto journal = root_ / ".local" / "save-journal.json"; detail::rejectSymlink(journal);
        if (fs::exists(journal)) return StoreError { "pending_recovery", "중단된 저장을 먼저 복구한 뒤 캐시를 정리해주세요.", {} };
        std::set<std::string> protectedHashes = protectedSnapshots;
        for (const auto& project : protectedProjects) {
            if (!project) return StoreError { "invalid_cache_pin", "보존할 편집 스냅샷이 없습니다.", {} };
            auto encoded = project::writeProjectJson(*project);
            if (const auto* errors = std::get_if<project::ValidationIssues>(&encoded)) return StoreError { "invalid_cache_pin", "보존할 편집 스냅샷이 유효하지 않습니다.", *errors };
            protectedHashes.insert(hashText(std::get<std::string>(encoded)));
        }
        const auto document = root_ / "project.json"; detail::rejectSymlink(document);
        if (fs::exists(document)) protectedHashes.insert(hashText(detail::readText(document)));
        struct Cached { fs::path path; fs::file_time_type modified; bool pinned; };
        std::vector<Cached> snapshots;
        for (const auto& item : fs::directory_iterator(root_ / ".local" / "snapshots")) {
            const auto& path = item.path();
            if (path.extension() != ".json" || !hashName(path.stem().string())) continue;
            detail::requireRegularFile(path); const auto text = detail::readText(path);
            if (hashText(text) != path.stem()) return StoreError { "cache_hash_mismatch", "캐시 해시가 일치하지 않아 원본을 보존했습니다.", {} };
            auto parsed = project::readProjectJson(text);
            if (const auto* errors = std::get_if<project::ValidationIssues>(&parsed)) return StoreError { "invalid_cache", "잘못된 캐시를 보존했습니다.", *errors };
            snapshots.push_back({ path, item.last_write_time(), protectedHashes.contains(path.stem().string()) });
        }
        std::sort(snapshots.begin(), snapshots.end(), [](const auto& a, const auto& b) { return a.modified == b.modified ? a.path > b.path : a.modified > b.modified; });
        std::vector<fs::path> remove;
        for (std::size_t index = 16; index < snapshots.size(); ++index) if (!snapshots[index].pinned) remove.push_back(snapshots[index].path);
        for (const auto& item : fs::directory_iterator(root_ / ".local" / "staging")) {
            if (!stageName(item.path().filename().string())) continue;
            detail::requireRegularFile(item.path()); remove.push_back(item.path());
        }
        CacheCollection result;
        for (const auto& path : remove) { const auto bytes = fs::file_size(path); detail::removeFile(path); ++result.files; result.bytes += bytes; }
        return result;
    } catch (const std::exception& error) { return StoreError { "cache_io", error.what(), {} }; }
}
}
