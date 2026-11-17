#include "version/GitRepository.h"
#include "version/RemoteSync.h"
#include "storage/FileIO.h"
#include <nlohmann/json.hpp>
#include <cstdlib>
#include <iostream>
#ifdef _WIN32
#include <windows.h>
#endif

namespace {
using Json = nlohmann::json;
using namespace ayotbi;
std::string utf8(const std::filesystem::path& path) { const auto bytes = path.u8string(); return { bytes.begin(), bytes.end() }; }
std::filesystem::path path(const std::string& text) { return std::filesystem::path(std::u8string(text.begin(), text.end())); }
int output(Json value, int code = 0) { value["protocolVersion"] = 1; std::cout << value.dump(2) << '\n'; return code; }
template <typename T> T success(storage::StoreResult<T> value)
{
    if (const auto* error = std::get_if<storage::StoreError>(&value)) throw *error;
    return std::get<T>(std::move(value));
}
Json status(const version::RepositoryStatus& value)
{
    return { { "initialised", value.initialised }, { "gitVersion", value.gitVersion }, { "lfsVersion", value.lfsVersion }, { "branch", value.branch },
        { "head", value.head ? Json(*value.head) : Json(nullptr) }, { "committedSourceHash", value.committedSourceHash ? Json(*value.committedSourceHash) : Json(nullptr) },
        { "savedSourceHash", value.savedSourceHash ? Json(*value.savedSourceHash) : Json(nullptr) } };
}
int execute(const std::vector<std::string>& args)
{
    try {
        if (args.size() == 2 && args[1] == "tools") {
            const auto tools = version::discoverTools();
            return output({ { "ok", true }, { "git", utf8(tools.git) }, { "lfs", utf8(tools.lfs) }, { "found", !tools.git.empty() && !tools.lfs.empty() } });
        }
        if (args.size() < 3) return output({ { "ok", false }, { "code", "usage" }, { "message", "ayotbi-version tools | init/status/log/branches/active-workspace <folder> | commit <folder> <request.json> | branch-create <folder> <name> <sourceBranch> <expectedHead> | workspace-prepare <folder> <branch> <expectedHead>" } }, 2);
        if (args.size() == 6 && (args[1] == "remote-push" || args[1] == "remote-fetch" || args[1] == "remote-pull")) {
            const auto* token = std::getenv("AYOTBI_REMOTE_TOKEN");
            const version::RemoteAccess access { { args[3], args[4], args[5] }, token ? token : "" };
            const auto folder = path(args[2]);
            const auto result = success(args[1] == "remote-push" ? version::pushRemote(folder, access)
                : args[1] == "remote-fetch" ? version::fetchRemote(folder, access) : version::pullRemote(folder, access));
            return output({ { "ok", true }, { "commit", result.commit }, { "folder", utf8(result.folder) } });
        }
        if (args.size() == 6 && args[1] == "remote-update") {
            // Pull into the current branch: fetch with media, then fast-forward or record a merge commit.
            const auto* token = std::getenv("AYOTBI_REMOTE_TOKEN");
            const version::RemoteAccess access { { args[3], args[4], args[5] }, token ? token : "" };
            const auto folder = path(args[2]);
            const auto fetched = success(version::fetchRemoteForPull(folder, access));
            version::GitRepository repository(folder);
            const auto current = success(repository.status());
            if (!current.head || !fetched.incomingOutgoing || fetched.incomingOutgoing->first == 0)
                return output({ { "ok", true }, { "outcome", "upToDate" }, { "commit", current.head ? Json(*current.head) : Json(nullptr) } });

            const version::BranchAdvance advance { current.branch, *current.head, success(storage::ProjectStore(folder).load()).documentHash };
            if (fetched.incomingOutgoing->second == 0) {
                const auto result = success(repository.fastForward(advance, fetched.commit));
                return output({ { "ok", true }, { "outcome", "fastForward" }, { "commit", result.commit } });
            }
            const auto author = success(repository.configuredAuthor());
            if (!author) return output({ { "ok", false }, { "code", "git_author" }, { "message", "Git 설정에 작성자 이름과 이메일이 필요합니다." } }, 1);
            const auto candidate = success(repository.prepareMerge({ { current.branch, *current.head }, { version::trackingReference(access.link), fetched.commit }, {} }));
            const auto result = success(repository.mergeIntoBranch(advance, *candidate, *author, "Merge remote branch '" + args[5] + "'"));
            return output({ { "ok", true }, { "outcome", "merged" }, { "commit", result.commit } });
        }
        version::GitRepository repository(path(args[2])); const auto& command = args[1];
        if (args.size() == 3 && command == "init") return output({ { "ok", true }, { "repository", status(success(repository.initialise())) } });
        if (args.size() == 3 && command == "status") return output({ { "ok", true }, { "repository", status(success(repository.status())) } });
        if (args.size() == 3 && command == "log") {
            Json entries = Json::array();
            for (const auto& entry : success(repository.history())) entries.push_back({ { "commit", entry.commit }, { "parents", entry.parents }, { "message", entry.message },
                { "author", { { "name", entry.author.name }, { "email", entry.author.email } } }, { "timestamp", entry.timestamp } });
            return output({ { "ok", true }, { "entries", entries } });
        }
        if (args.size() == 3 && command == "branches") {
            Json branches = Json::array();
            for (const auto& branch : success(repository.branches())) branches.push_back({ { "name", branch.name }, { "head", branch.head },
                { "workspace", branch.workspace ? Json(utf8(*branch.workspace)) : Json(nullptr) }, { "managedWorkspace", branch.managedWorkspace } });
            return output({ { "ok", true }, { "branches", branches } });
        }
        if (args.size() == 6 && command == "branch-create") {
            const auto branch = success(repository.createBranch({ args[3], args[4], args[5] }));
            return output({ { "ok", true }, { "branch", branch.name }, { "head", branch.head } });
        }
        if (args.size() == 5 && command == "workspace-prepare") {
            const auto candidate = success(repository.prepareWorkspace(args[3], args[4]));
            return output({ { "ok", true }, { "folder", utf8(candidate.folder) }, { "branch", candidate.branch }, { "head", candidate.expectedHead },
                { "documentHash", candidate.stored.documentHash }, { "created", candidate.created }, { "requiresRuntimeValidation", true } });
        }
        if (args.size() == 3 && command == "active-workspace") return output({ { "ok", true }, { "folder", utf8(success(repository.activeWorkspace())) } });
        if (args.size() == 4 && command == "commit") {
            const auto json = Json::parse(storage::detail::readText(path(args[3]), 65536));
            version::CommitRequest request; request.expectedDocumentHash = json.at("expectedDocumentHash").get<std::string>();
            request.branch = json.at("branch").get<std::string>(); request.message = json.at("message").get<std::string>();
            if (!json.at("expectedHead").is_null()) request.expectedHead = json.at("expectedHead").get<std::string>();
            request.author = { json.at("author").at("name").get<std::string>(), json.at("author").at("email").get<std::string>() };
            const auto result = success(repository.commitSaved(request));
            return output({ { "ok", true }, { "commit", result.commit }, { "branch", result.branch }, { "sourceHash", result.sourceHash },
                { "indexSynchronized", result.indexSynchronized }, { "notice", result.notice } });
        }
        return output({ { "ok", false }, { "code", "usage" }, { "message", "Unknown command or invalid arguments" } }, 2);
    } catch (const storage::StoreError& error) { return output({ { "ok", false }, { "code", error.code }, { "message", error.message } }, 1); }
    catch (const std::exception& error) { return output({ { "ok", false }, { "code", "invalid_request" }, { "message", error.what() } }, 2); }
}
}
#ifdef _WIN32
int wmain(int argc, wchar_t* argv[])
{
    std::vector<std::string> args;
    for (int index = 0; index < argc; ++index) {
        const auto size = WideCharToMultiByte(CP_UTF8, 0, argv[index], -1, nullptr, 0, nullptr, nullptr);
        std::string argument(static_cast<std::size_t>(size), '\0');
        WideCharToMultiByte(CP_UTF8, 0, argv[index], -1, argument.data(), size, nullptr, nullptr); argument.pop_back(); args.push_back(std::move(argument));
    }
    return execute(args);
}
#else
int main(int argc, char* argv[]) { return execute({ argv, argv + argc }); }
#endif
