#include <catch2/catch_test_macros.hpp>

#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "TempDir.hpp"

import cmd;
import core;
import error;
import project;

namespace {

using cup::test::TempDir;
using project::Config;
using project::Task;

class ScopedCwd {
public:
    explicit ScopedCwd(const std::filesystem::path& dir)
        : previous_(std::filesystem::current_path()) {
        std::filesystem::current_path(dir);
    }
    ~ScopedCwd() { std::filesystem::current_path(previous_); }
    ScopedCwd(const ScopedCwd&) = delete;
    ScopedCwd& operator=(const ScopedCwd&) = delete;

private:
    std::filesystem::path previous_;
};

struct Call {
    std::filesystem::path dir;
    std::string command;
    std::vector<std::string> args;
};

// Records what reaches the platform's shell and answers with result.
class ShellStub {
public:
    explicit ShellStub(std::expected<int, error::Error> result)
        : previous_(core::run_shell_command_func()) {
        core::run_shell_command_func() = [this, result = std::move(result)](
                                             const std::filesystem::path& dir,
                                             std::string_view command,
                                             std::span<const std::string> args) {
            calls.push_back({dir, std::string(command), {args.begin(), args.end()}});
            return result;
        };
    }
    ~ShellStub() { core::run_shell_command_func() = std::move(previous_); }
    ShellStub(const ShellStub&) = delete;
    ShellStub& operator=(const ShellStub&) = delete;

    std::vector<Call> calls;

private:
    core::RunShellCommandFunc previous_;
};

void write_project(const TempDir& dir, std::vector<Task> tasks) {
    REQUIRE(project::write_config(
                dir.path(), Config{.name = "demo", .cpp_standard = 23, .tasks = std::move(tasks)})
                .has_value());
}

std::vector<Task> two_tasks() {
    return {Task{.name = "lint", .command = "tidy src", .description = "lint it"},
            Task{.name = "build", .command = "make-docs"}};
}

}  // namespace

TEST_CASE("run_task runs the command from the project root with the arguments", "[cmd][task]") {
    const TempDir dir;
    write_project(dir, two_tasks());
    std::filesystem::create_directories(dir.path() / "src" / "deep");
    const ScopedCwd cwd(dir.path() / "src" / "deep");
    ShellStub shell(0);

    REQUIRE(cmd::run_task(std::vector<std::string>{"lint", "--fix", "a b"}).has_value());
    REQUIRE(shell.calls.size() == 1);
    REQUIRE(std::filesystem::equivalent(shell.calls[0].dir, dir.path()));
    REQUIRE(shell.calls[0].command == "tidy src");
    REQUIRE(shell.calls[0].args == std::vector<std::string>{"--fix", "a b"});
}

TEST_CASE("a failing task makes cup exit with its exit code", "[cmd][task]") {
    const TempDir dir;
    write_project(dir, two_tasks());
    const ScopedCwd cwd(dir.path());
    const ShellStub shell(7);

    const auto result = cmd::run_task(std::vector<std::string>{"lint"});
    REQUIRE_FALSE(result.has_value());
    REQUIRE(error::is_exit(result.error()));
    REQUIRE(result.error().exit_status() == 7);
    REQUIRE(cmd::run_main(std::vector<std::string>{"task", "lint"}) == 7);
}

TEST_CASE("run_task reports a shell that cannot start", "[cmd][task]") {
    const TempDir dir;
    write_project(dir, two_tasks());
    const ScopedCwd cwd(dir.path());
    const ShellStub shell(std::unexpected(error::Error("starting sh")));

    const auto result = cmd::run_task(std::vector<std::string>{"lint"});
    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error().message() == "starting sh");
    REQUIRE(cmd::run_main(std::vector<std::string>{"task", "lint"}) == 1);
}

TEST_CASE("an unknown task names the available ones and runs nothing", "[cmd][task]") {
    const TempDir dir;
    write_project(dir, two_tasks());
    const ScopedCwd cwd(dir.path());
    const ShellStub shell(0);

    const auto result = cmd::run_task(std::vector<std::string>{"nope"});
    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error().message() == "no such task \"nope\" (available: lint, build)");
    REQUIRE(shell.calls.empty());
}

TEST_CASE("run_task without tasks lists nothing and knows no name", "[cmd][task]") {
    const TempDir dir;
    write_project(dir, {});
    const ScopedCwd cwd(dir.path());

    REQUIRE(cmd::run_task({}).has_value());
    REQUIRE(cmd::run_task(std::vector<std::string>{"--names"}).has_value());
    const auto result = cmd::run_task(std::vector<std::string>{"nope"});
    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error().message().contains("declares no tasks"));
}

TEST_CASE("run_task outside a project reports it", "[cmd][task]") {
    const TempDir dir;
    const ScopedCwd cwd(dir.path());
    const auto result = cmd::run_task({});
    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error().message().contains("not inside a cup project"));
}
