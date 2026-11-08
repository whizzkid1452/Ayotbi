#pragma once

#include "GitRepository.h"
#include "VersionFormat.h"
#include <stdexcept>

namespace ayotbi::version::detail {
namespace fs = std::filesystem;
struct Failure : std::runtime_error {
    std::string code;
    Failure(std::string value, std::string message) : std::runtime_error(std::move(message)), code(std::move(value)) {}
};
template <typename T> T stored(storage::StoreResult<T> value)
{
    if (const auto* error = std::get_if<storage::StoreError>(&value)) throw Failure(error->code, error->message);
    return std::get<T>(std::move(value));
}
struct Cleanup {
    fs::path folder;
    bool preserve = false;
    ~Cleanup();
};
process::Environment environment(const GitTools&);
void checkTools(const GitTools&);
std::string utf8(const fs::path&);
fs::path path(const std::string&);
std::string hash(const std::string&);
std::string trim(std::string);
bool oid(const std::string&);
void require(bool, const char* code, const std::string& message);
void validateBranchText(const std::string&);
void validateCommitText(const Author&, const std::string& message);
std::string checked(const process::CommandResult&, bool* preserve = nullptr);
storage::StoreError error(const std::exception&);
std::string canonical(const project::Project&);
fs::path temporary(const fs::path& parent, const std::string& prefix);
std::optional<std::string> fingerprint(const fs::path&);
void copyContent(const fs::path& source, const fs::path& destination, const std::string& expectedHash, const std::function<bool()>& cancelled);
std::vector<std::string> split(const std::string&, char separator);
}
