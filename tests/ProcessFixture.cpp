#include <chrono>
#include <thread>
#include "process/Command.h"
#include <nlohmann/json.hpp>
#include <iostream>
#ifdef _WIN32
#include <windows.h>
#endif

int fixture(const std::vector<std::string>& args)
{
    if (args.size() < 2 || args[1] == "wait") { std::this_thread::sleep_for(std::chrono::seconds(30)); return 0; }
    if (args[1] == "flood") { for (int i = 0; i < 10000; ++i) std::cout << std::string(4096, 'x') << std::flush; return 0; }
    if (args[1] == "echo") {
        const auto environment = ayotbi::process::currentEnvironment(); const auto found = environment.find("AYOTBI_PROCESS_TEST_VALUE");
        const auto cwd = std::filesystem::current_path().u8string();
        std::cout << nlohmann::json { { "arguments", args }, { "cwd", std::string(cwd.begin(), cwd.end()) },
            { "environment", found == environment.end() ? "" : found->second } }.dump();
        std::cerr << "controlled stderr"; return 7;
    }
    return 2;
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
    return fixture(args);
}
#else
int main(int argc, char* argv[]) { return fixture({ argv, argv + argc }); }
#endif
