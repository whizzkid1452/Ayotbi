#include "ControlWire.h"

#include "project/ProjectJson.h"

#include <array>
#include <chrono>
#include <stdexcept>

#if JUCE_MAC
#include <Security/Security.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#elif JUCE_WINDOWS
#include <windows.h>
#include <bcrypt.h>
#include <sddl.h>
#endif

namespace ayotbi::control {
namespace {

constexpr std::size_t frameLimit = 1024 * 1024;
constexpr auto descriptorLimit = 4096;

#if JUCE_WINDOWS
struct Handle {
    HANDLE value;
    ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
};
#endif

}

juce::File sessionDirectory()
{
    const auto override = juce::SystemStats::getEnvironmentVariable("AYOTBI_CONTROL_DIR", {});
    if (override.isNotEmpty()) {
        if (!juce::File::isAbsolutePath(override))
            throw std::runtime_error("AYOTBI_CONTROL_DIR requires an absolute path");
        return juce::File(override);
    }

    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Ayotbi/Control");
}

std::string secureToken()
{
    std::array<unsigned char, 32> bytes {};
#if JUCE_MAC
    if (SecRandomCopyBytes(kSecRandomDefault, bytes.size(), bytes.data()) != errSecSuccess)
        throw std::runtime_error("System random generator failed");
#elif JUCE_WINDOWS
    if (BCryptGenRandom(nullptr, bytes.data(), static_cast<ULONG>(bytes.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
        throw std::runtime_error("System random generator failed");
#endif
    return juce::Base64::toBase64(bytes.data(), bytes.size()).toStdString();
}

void publishSession(const juce::File& file, const Json& data)
{
    if (file.getParentDirectory().createDirectory().failed())
        throw std::runtime_error("Cannot create the control session directory");

    const auto bytes = data.dump();
    juce::TemporaryFile temporary(file);
    const auto& path = temporary.getFile();
#if JUCE_MAC
    const int fd = open(path.getFullPathName().toRawUTF8(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) throw std::runtime_error("Cannot create private control descriptor");
    const auto written = write(fd, bytes.data(), bytes.size());
    const auto closed = close(fd);
    if (written != static_cast<ssize_t>(bytes.size()) || closed != 0)
        throw std::runtime_error("Cannot write control descriptor");
#elif JUCE_WINDOWS
    // OWNER RIGHTS grants access only to the owner of the newly created file.
    PSECURITY_DESCRIPTOR descriptor {};
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;OW)", SDDL_REVISION_1, &descriptor, nullptr))
        throw std::runtime_error("Cannot create private control descriptor permissions");
    SECURITY_ATTRIBUTES security { sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE };
    {
        const Handle handle { CreateFileW(path.getFullPathName().toWideCharPointer(), GENERIC_WRITE, 0,
            &security, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr) };
        LocalFree(descriptor);
        DWORD written {};
        if (handle.value == INVALID_HANDLE_VALUE
            || !WriteFile(handle.value, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr)
            || written != bytes.size())
            throw std::runtime_error("Cannot write private control descriptor");
    }
#endif
    if (!temporary.overwriteTargetFileWithTemporary())
        throw std::runtime_error("Cannot publish control descriptor");
}

Json readSession(const juce::File& file)
{
    std::array<char, descriptorLimit + 1> buffer {};
    std::size_t count {};
#if JUCE_MAC
    const int fd = open(file.getFullPathName().toRawUTF8(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) throw std::runtime_error("Cannot open control descriptor");
    struct stat attributes {};
    const auto actual = fstat(fd, &attributes) == 0 && S_ISREG(attributes.st_mode)
        && attributes.st_uid == geteuid() && (attributes.st_mode & 077) == 0
        ? read(fd, buffer.data(), buffer.size()) : -1;
    close(fd);
    if (actual <= 0) throw std::runtime_error("Cannot read private control descriptor");
    count = static_cast<std::size_t>(actual);
#elif JUCE_WINDOWS
    const Handle handle { CreateFileW(file.getFullPathName().toWideCharPointer(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr) };
    BY_HANDLE_FILE_INFORMATION attributes {};
    DWORD actual {};
    if (handle.value == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(handle.value, &attributes)
        || (attributes.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))
        || !ReadFile(handle.value, buffer.data(), static_cast<DWORD>(buffer.size()), &actual, nullptr))
        throw std::runtime_error("Cannot read private control descriptor");
    count = actual;
#endif
    if (count > descriptorLimit) throw std::runtime_error("Control descriptor too large");

    return project::detail::parseCheckedJson(std::string_view(buffer.data(), count));
}

Json readFrame(juce::StreamingSocket& socket, int timeoutMs, const StopRequested& stopped)
{
    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
    std::string frame;
    std::array<char, 4096> buffer {};
    while (Clock::now() < deadline && (!stopped || !stopped())) {
        const auto ready = socket.waitUntilReady(true, 50);
        if (ready < 0) break;
        if (ready == 0) continue;

        const auto count = socket.read(buffer.data(), static_cast<int>(buffer.size()), false);
        if (count <= 0) break;

        const std::string_view bytes(buffer.data(), static_cast<std::size_t>(count));
        const auto newline = bytes.find('\n');
        frame.append(bytes.substr(0, newline));
        if (frame.size() > frameLimit) throw std::runtime_error("Control frame too large");
        if (newline != std::string_view::npos) return project::detail::parseCheckedJson(frame);
    }

    throw std::runtime_error("Control connection closed or timed out before a complete response");
}

void writeFrame(juce::StreamingSocket& socket, const Json& payload, const StopRequested& stopped)
{
#if JUCE_MAC
    const int disableSigPipe = 1;
    if (setsockopt(socket.getRawSocketHandle(), SOL_SOCKET, SO_NOSIGPIPE, &disableSigPipe, sizeof(disableSigPipe)) != 0)
        throw std::runtime_error("Could not configure control socket");
#endif

    auto bytes = payload.dump();
    if (bytes.size() > frameLimit) throw std::runtime_error("Control frame too large");
    bytes.push_back('\n');

    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + std::chrono::seconds(2);
    std::size_t offset = 0;
    while (offset < bytes.size() && Clock::now() < deadline && (!stopped || !stopped())) {
        const auto ready = socket.waitUntilReady(false, 50);
        if (ready < 0) break;
        if (ready == 0) continue;

        const auto remaining = std::min<std::size_t>(4096, bytes.size() - offset);
        const auto count = socket.write(bytes.data() + offset, static_cast<int>(remaining));
        if (count <= 0) break;
        offset += static_cast<std::size_t>(count);
    }

    if (offset != bytes.size()) throw std::runtime_error("Control frame was not delivered");
}

Json rpcError(const Json& id, int code, std::string name, std::string message)
{
    return { { "jsonrpc", "2.0" }, { "id", id }, { "error",
        { { "code", code }, { "message", std::move(message) }, { "data", { { "code", std::move(name) } } } } } };
}

}
