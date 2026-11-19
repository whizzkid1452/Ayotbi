#pragma once

#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace ayotbi::storage::detail {
namespace fs = std::filesystem;
void ensureDirectory(const fs::path&);
void requireRegularFile(const fs::path&);
void rejectSymlink(const fs::path&);
void syncDirectory(const fs::path&);
void replaceFile(const fs::path& source, const fs::path& destination);
void publishNewFile(const fs::path& source, const fs::path& destination);
void removeFile(const fs::path&);
std::string readText(const fs::path&, std::size_t maxBytes = 64 * 1024 * 1024);

class FileLock {
public:
    explicit FileLock(const fs::path&);
    ~FileLock();
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class StagedDirectory {
public:
    explicit StagedDirectory(const fs::path& parent);
    ~StagedDirectory();
    StagedDirectory(const StagedDirectory&) = delete;
    StagedDirectory& operator=(const StagedDirectory&) = delete;
    void publish(const fs::path& destination);
    [[nodiscard]] const fs::path& path() const { return path_; }
private:
    fs::path path_;
};

class StagedFile {
public:
    explicit StagedFile(const fs::path& stagingDirectory);
    ~StagedFile();
    StagedFile(const StagedFile&) = delete;
    StagedFile& operator=(const StagedFile&) = delete;
    void append(std::span<const char>);
    void finish();
    [[nodiscard]] const fs::path& path() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
void atomicWrite(const fs::path& stagingDirectory, const fs::path& destination, std::string_view);
}
