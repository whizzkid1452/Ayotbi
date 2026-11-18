#include "FileIO.h"

#include <algorithm>
#include <array>
#include <fstream>
#include <random>
#include <stdexcept>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#ifdef __APPLE__
#include <stdio.h>
#elif defined(__linux__)
#include <linux/fs.h>
#include <sys/syscall.h>
#endif
#endif

namespace ayotbi::storage::detail {
namespace {
[[noreturn]] void fail(const char* operation)
{
#ifdef _WIN32
    throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), operation);
#else
    throw std::system_error(errno, std::generic_category(), operation);
#endif
}
void renameNewEntry(const fs::path& source, const fs::path& destination)
{
#ifdef _WIN32
    if (!MoveFileExW(source.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH)) fail("publish storage entry");
#elif defined(__APPLE__)
    if (::renamex_np(source.c_str(), destination.c_str(), RENAME_EXCL) != 0) fail("publish storage entry");
#elif defined(__linux__)
    if (::syscall(SYS_renameat2, AT_FDCWD, source.c_str(), AT_FDCWD, destination.c_str(), RENAME_NOREPLACE) != 0)
        fail("publish storage entry");
#else
    throw std::runtime_error("Atomic storage publication is unavailable");
#endif

}

std::string randomName()
{
    std::random_device random;
    constexpr char hex[] = "0123456789abcdef";
    std::string result = "stage-";
    for (int i = 0; i < 32; ++i) result += hex[random() & 15];
    return result;
}
}

void rejectSymlink(const fs::path& path)
{
    if (fs::is_symlink(fs::symlink_status(path))) throw std::runtime_error("Symbolic links are not allowed in project storage");
#ifdef _WIN32
    const auto attributes = GetFileAttributesW(path.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
        throw std::runtime_error("Reparse points are not allowed in project storage");
#endif
}
void ensureDirectory(const fs::path& path)
{
    rejectSymlink(path);
    if (!fs::exists(path)) fs::create_directories(path);
    if (!fs::is_directory(path)) throw std::runtime_error("Storage directory is not a directory");
}
void requireRegularFile(const fs::path& path)
{
    rejectSymlink(path);
    if (!fs::is_regular_file(path)) throw std::runtime_error("Expected a regular storage file");
}
void syncDirectory(const fs::path& path)
{
#ifndef _WIN32
    const auto fd = ::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) fail("open directory");
    const auto status = ::fsync(fd);
    const auto saved = errno;
    ::close(fd);
    if (status != 0) { errno = saved; fail("fsync directory"); }
#else
    (void)path; // MoveFileExW uses WRITE_THROUGH; Windows has no portable directory fsync.
#endif
}
void replaceFile(const fs::path& source, const fs::path& destination)
{
    requireRegularFile(source);
    rejectSymlink(destination);
#ifdef _WIN32
    if (!MoveFileExW(source.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) fail("replace file");
#else
    if (::rename(source.c_str(), destination.c_str()) != 0) fail("rename file");
#endif
    syncDirectory(destination.parent_path());
    if (source.parent_path() != destination.parent_path()) syncDirectory(source.parent_path());
}
void publishNewFile(const fs::path& source, const fs::path& destination)
{
    requireRegularFile(source);
    rejectSymlink(destination);
    renameNewEntry(source, destination);
    syncDirectory(destination.parent_path());
    if (source.parent_path() != destination.parent_path()) syncDirectory(source.parent_path());
}

void removeFile(const fs::path& path)
{
    rejectSymlink(path);
    if (fs::exists(path)) {
        requireRegularFile(path);
        fs::remove(path);
        syncDirectory(path.parent_path());
    }
}
std::string readText(const fs::path& path, std::size_t maxBytes)
{
    requireRegularFile(path);
    std::ifstream stream(path, std::ios::binary);
    if (!stream) throw std::runtime_error("Cannot open document");
    std::string result;
    std::array<char, 64 * 1024> buffer;
    while (stream) {
        stream.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto count = static_cast<std::size_t>(stream.gcount());
        if (count > maxBytes - result.size()) throw std::runtime_error("Document size limit exceeded");
        result.append(buffer.data(), count);
    }
    if (!stream.eof()) throw std::runtime_error("Document read failed");
    return result;
}

struct FileLock::Impl {
#ifdef _WIN32
    HANDLE handle = INVALID_HANDLE_VALUE;
    ~Impl() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
#else
    int fd = -1;
    ~Impl() { if (fd >= 0) ::close(fd); }
#endif
};
FileLock::FileLock(const fs::path& path) : impl_(std::make_unique<Impl>())
{
    rejectSymlink(path);
#ifdef _WIN32
    impl_->handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (impl_->handle == INVALID_HANDLE_VALUE) fail("open lock");
    OVERLAPPED overlap {};
    if (!LockFileEx(impl_->handle, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &overlap)) fail("lock project");
#else
    impl_->fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (impl_->fd < 0) fail("open lock");
    if (::flock(impl_->fd, LOCK_EX | LOCK_NB) != 0) fail("lock project");
#endif
}
FileLock::~FileLock() = default;

StagedDirectory::StagedDirectory(const fs::path& parent) : path_(parent / (".ayotbi-" + randomName()))
{
    if (!fs::create_directory(path_)) throw std::runtime_error("Cannot reserve staging directory");
}

StagedDirectory::~StagedDirectory()
{
    if (path_.empty()) return;

    std::error_code ignored;
    fs::remove_all(path_, ignored);
}

void StagedDirectory::publish(const fs::path& destination)
{
    if (path_.empty() || destination.parent_path() != path_.parent_path())
        throw std::invalid_argument("A staged directory must publish beside its source");

    renameNewEntry(path_, destination);

    path_.clear();
    syncDirectory(destination.parent_path());
}

struct StagedFile::Impl {
    fs::path path;
    bool finished = false;
#ifdef _WIN32
    HANDLE handle = INVALID_HANDLE_VALUE;
    ~Impl() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
#else
    int fd = -1;
    ~Impl() { if (fd >= 0) ::close(fd); }
#endif
};
StagedFile::StagedFile(const fs::path& stagingDirectory) : impl_(std::make_unique<Impl>())
{
    impl_->path = stagingDirectory / randomName();
#ifdef _WIN32
    impl_->handle = CreateFileW(impl_->path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (impl_->handle == INVALID_HANDLE_VALUE) fail("create staged file");
#else
    impl_->fd = ::open(impl_->path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (impl_->fd < 0) fail("create staged file");
#endif
}
StagedFile::~StagedFile()
{
    const auto file = impl_->path;
    impl_.reset();
    std::error_code ignored;
    fs::remove(file, ignored);
}
void StagedFile::append(std::span<const char> bytes)
{
    if (impl_->finished) throw std::logic_error("Staged file is already finished");
    while (!bytes.empty()) {
#ifdef _WIN32
        const auto size = static_cast<DWORD>((std::min)(bytes.size(), std::size_t { 1024 * 1024 }));
        DWORD written = 0;
        if (!WriteFile(impl_->handle, bytes.data(), size, &written, nullptr) || written == 0) fail("write staged file");
#else
        const auto written = ::write(impl_->fd, bytes.data(), bytes.size());
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) fail("write staged file");
#endif
        bytes = bytes.subspan(static_cast<std::size_t>(written));
    }
}
void StagedFile::finish()
{
    if (impl_->finished) return;
#ifdef _WIN32
    if (!FlushFileBuffers(impl_->handle)) fail("flush staged file");
    const auto handle = impl_->handle;
    impl_->handle = INVALID_HANDLE_VALUE;
    if (!CloseHandle(handle)) fail("close staged file");
#else
    if (::fsync(impl_->fd) != 0) fail("fsync staged file");
#ifdef __APPLE__
    if (::fcntl(impl_->fd, F_FULLFSYNC) != 0) fail("full sync staged file");
#endif
    const auto fd = impl_->fd;
    impl_->fd = -1;
    if (::close(fd) != 0) fail("close staged file");
#endif
    impl_->finished = true;
}
const fs::path& StagedFile::path() const { return impl_->path; }
void atomicWrite(const fs::path& stagingDirectory, const fs::path& destination, std::string_view text)
{
    StagedFile staged(stagingDirectory);
    staged.append({ text.data(), text.size() });
    staged.finish();
    replaceFile(staged.path(), destination);
}
}
