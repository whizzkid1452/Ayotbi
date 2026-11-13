#include "process/Command.h"
#include <nlohmann/json.hpp>
#include <chrono>
#include <iostream>
#include <random>
#include <stdexcept>

namespace {
int checks = 0;
void require(bool value, const char* message) { ++checks; if (!value) throw std::runtime_error(message); }
void run()
{
    using namespace ayotbi::process;
    const auto root = std::filesystem::temp_directory_path() / ("ayotbi-process-" + std::to_string(std::random_device {}())) / std::filesystem::path(u8"한글 경로");
    std::filesystem::create_directories(root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::error_code error; std::filesystem::remove_all(path, error); } } cleanup { root.parent_path() };
    Command command; command.workingDirectory = root; command.environment = currentEnvironment(); command.environment["AYOTBI_PROCESS_TEST_VALUE"] = "값 공백 & $ literal";
    command.arguments = { AYOTBI_PROCESS_FIXTURE, "echo", "한글 띄어쓰기", "", "quote\" and \\", "$(touch injected) ; & < >", "trailing\\" };
    auto result = ayotbi::process::run(command);
    require(result.started && result.stopped && result.exitCode == 7 && !result.succeeded(), "Nonzero process status lost");
    require(result.error == "controlled stderr", "stderr missing");
    const auto report = nlohmann::json::parse(result.output); const auto cwd = report.at("cwd").get<std::string>();
    require(report.at("arguments").get<std::vector<std::string>>() == command.arguments, "Arguments were reinterpreted or Unicode lost");
    require(report.at("environment") == "값 공백 & $ literal"
        && std::filesystem::equivalent(std::filesystem::path(std::u8string(cwd.begin(), cwd.end())), root), "Environment/cwd lost");
    require(!std::filesystem::exists(root / "injected"), "Arguments executed by a shell");
    command.arguments = { AYOTBI_PROCESS_FIXTURE, "flood" }; command.outputLimitBytes = 8192;
    result = ayotbi::process::run(command); require(result.started && result.stopped && result.outputLimited && result.output.size() + result.error.size() <= 8192, "Output flood was not bounded/reaped");
    command.arguments = { AYOTBI_PROCESS_FIXTURE, "wait" }; command.timeoutMs = 30;
    result = ayotbi::process::run(command); require(result.started && result.stopped && result.timedOut, "Timeout did not stop process");
    command.timeoutMs = 5000; int polls = 0; command.cancelled = [&] { return ++polls > 2; };
    result = ayotbi::process::run(command); require(result.started && result.stopped && result.cancelled && !result.timedOut, "Cancellation did not stop process");
    command.cancelled = []() -> bool { throw std::runtime_error("callback failure"); };
    result = ayotbi::process::run(command); require(result.controlFailed && !result.started, "Control failure started a process");

    const auto missingExecutable = (root / "missing-executable").u8string();
    command.cancelled = {};
    command.arguments = { std::string(missingExecutable.begin(), missingExecutable.end()) };
    result = ayotbi::process::run(command); require(!result.started && !result.startError.empty(), "Missing executable reported success");
    command.arguments = { AYOTBI_PROCESS_FIXTURE, std::string("bad\0argument", 12) }; bool rejected = false;
    try { (void) ayotbi::process::run(command); } catch (const std::invalid_argument&) { rejected = true; }
    require(rejected, "NUL argument accepted");
}
}
int main()
{
    try { run(); std::cout << checks << " process checks passed\n"; return 0; }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
