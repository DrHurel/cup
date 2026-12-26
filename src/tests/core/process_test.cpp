#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "TempDir.hpp"

import core;

// Portable coverage of core's process and env layers: every case here
// runs a real child (child_helper.cpp) rather than sh/true/false, so the same
// suite exercises fork/execvp on POSIX and CreateProcessW — including its
// command-line quoting — on Windows. platform_test.cpp keeps the POSIX-only
// cases (a pty, injected fork/pipe failures, signals).

namespace {

using cup::test::TempDir;

constexpr std::string_view kHelper = CUP_CHILD_HELPER;

std::filesystem::path here() { return std::filesystem::current_path(); }

// Sets (or, with nullopt, unsets) an environment variable for the test's
// lifetime, restoring the previous value afterward. Duplicated per file, as
// logging_test.cpp's ScopedEnv explains.
class ScopedEnv {
public:
    ScopedEnv(const char* name, std::optional<std::string_view> value) : name_(name) {
        if (const char* prev = std::getenv(name); prev != nullptr) {
            previous_ = prev;
        }
        if (value.has_value()) {
            ::setenv(name_, std::string(*value).c_str(), 1);
        } else {
            ::unsetenv(name_);
        }
    }
    ~ScopedEnv() {
        if (previous_.has_value()) {
            ::setenv(name_, previous_->c_str(), 1);
        } else {
            ::unsetenv(name_);
        }
    }
    ScopedEnv(const ScopedEnv&) = delete;
    ScopedEnv& operator=(const ScopedEnv&) = delete;

private:
    const char* name_;
    std::optional<std::string> previous_;
};

}  // namespace

TEST_CASE("capture_command hands every argument to the child unchanged", "[process]") {
    // The cases Windows' flat command line has to quote and escape to survive
    // CommandLineToArgvW: spaces, embedded quotes, backslashes before a quote
    // and at the end, and the empty string.
    const std::vector<std::string> args{
        "args",          "plain",        "with space", R"(say "hi")", R"(C:\dir\)",
        R"(back\\slash)", R"(\"quoted\")", "",           "tab\there",
    };
    auto out = core::capture_command(here(), kHelper, args);
    REQUIRE(out.has_value());
    std::string expected;
    for (std::size_t i = 1; i < args.size(); ++i) {
        expected += "<" + args[i] + ">\n";
    }
    // A Windows child's text-mode stdout writes "\r\n".
    std::string got = *out;
    std::erase(got, '\r');
    REQUIRE(got == expected);
}

TEST_CASE("run_command succeeds for a zero exit and reports a non-zero one", "[process]") {
    REQUIRE(core::run_command(here(), kHelper, std::vector<std::string>{"exit", "0"})
                .has_value());

    const auto failed =
        core::run_command(here(), kHelper, std::vector<std::string>{"exit", "3"});
    REQUIRE_FALSE(failed.has_value());
    REQUIRE(failed.error().message().contains("exit status 3"));
}

TEST_CASE("capture_command reports a non-zero exit as an error", "[process]") {
    const auto failed =
        core::capture_command(here(), kHelper, std::vector<std::string>{"exit", "7"});
    REQUIRE_FALSE(failed.has_value());
    REQUIRE(failed.error().message().contains("exit status 7"));
}

TEST_CASE("run_command and capture_command run the child in dir", "[process]") {
    const TempDir dir;
    auto out = core::capture_command(dir.path(), kHelper, std::vector<std::string>{"cwd"});
    REQUIRE(out.has_value());
    std::string printed = *out;
    while (!printed.empty() && (printed.back() == '\n' || printed.back() == '\r')) {
        printed.pop_back();
    }
    REQUIRE(std::filesystem::equivalent(printed, dir.path()));
}

TEST_CASE("run_shell_command returns the command's own exit status", "[process][shell]") {
    const std::vector<std::string> none;
    REQUIRE(core::run_shell_command(here(), "exit 0", none) == 0);
    REQUIRE(core::run_shell_command(here(), "exit 42", none) == 42);
    const std::string helper = "\"" + std::string(kHelper) + "\"";
    REQUIRE(core::run_shell_command(here(), helper + " exit",
                                    std::vector<std::string>{"9"}) == 9);
}

TEST_CASE("run_shell_command runs in dir and appends each argument unchanged",
          "[process][shell]") {
    // Everything a shell could act on: sh's $ and backquotes, cmd's % and ^,
    // the operators both have, quotes and spaces.
    const std::vector<std::string> args{
        "plain", "with space", R"(say "hi")", "it's", "$HOME", "`id`", "$(id)", "%PATH%",
        "a&b",   "a|b",        "a>b",         "a;b",  "^",     "*",    "",      R"(C:\my dir\)",
    };
    const TempDir dir;
    // The redirection comes first so the appended arguments still reach the
    // helper; the trailing newline is what a multi-line TOML string ends with.
    const std::string command = "\"" + std::string(kHelper) + "\" args > out.txt\n";
    REQUIRE(core::run_shell_command(dir.path(), command, args) == 0);

    std::ifstream in(dir.path() / "out.txt");
    std::string got{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    std::erase(got, '\r');
    std::string expected;
    for (const auto& arg : args) {
        expected += "<" + arg + ">\n";
    }
    REQUIRE(got == expected);
}

TEST_CASE("run_shell_command reports a working directory it cannot enter", "[process][shell]") {
    const TempDir dir;
    const std::vector<std::string> none;
    const auto result = core::run_shell_command(dir.path() / "missing", "exit 0", none);
    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error().message().contains("starting"));
}

TEST_CASE("a missing program or working directory is an error, not a crash", "[process]") {
    const std::vector<std::string> none;
    REQUIRE_FALSE(core::run_command(here(), "cup-no-such-program-xyz", none).has_value());
    REQUIRE_FALSE(
        core::capture_command(here(), "cup-no-such-program-xyz", none).has_value());

    const TempDir dir;
    const auto missing = dir.path() / "does-not-exist";
    REQUIRE_FALSE(
        core::run_command(missing, kHelper, std::vector<std::string>{"exit", "0"})
            .has_value());
}

TEST_CASE("cache_dir prefers XDG_CACHE_HOME", "[env]") {
    const TempDir dir;
    const ScopedEnv xdg("XDG_CACHE_HOME", dir.path().string());
    REQUIRE(core::cache_dir() == dir.path() / "cup");
}

TEST_CASE("home_dir and cache_dir fall back to HOME", "[env]") {
    const TempDir dir;
    const ScopedEnv xdg("XDG_CACHE_HOME", std::nullopt);
    const ScopedEnv local("LOCALAPPDATA", std::nullopt);
    const ScopedEnv home("HOME", dir.path().string());
    REQUIRE(core::home_dir() == dir.path());
    REQUIRE(core::cache_dir() == dir.path() / ".cache" / "cup");
}

TEST_CASE("the platform's services file injects every service", "[services]") {
    // Whichever of posix/PosixServices.cpp or WindowsServices.cpp CMake
    // built: an entry it forgot would only surface as a bad_function_call at
    // the first use, so check them all up front.
    const auto& s = core::services();
    REQUIRE(static_cast<bool>(s.run_command));
    REQUIRE(static_cast<bool>(s.capture_command));
    REQUIRE(static_cast<bool>(s.run_shell_command));
    REQUIRE(static_cast<bool>(s.http_get));
    REQUIRE(static_cast<bool>(s.is_tty));
    REQUIRE(static_cast<bool>(s.enter_raw_mode));
    REQUIRE(static_cast<bool>(s.init_console));
    REQUIRE(static_cast<bool>(s.read_input));
    REQUIRE(static_cast<bool>(s.home_dir));
    REQUIRE(static_cast<bool>(s.native_cache_dir));
    REQUIRE_FALSE(s.default_shell.empty());
}

TEST_CASE("init_console is safe to call off a console", "[services]") {
    core::init_console();
    SUCCEED();
}
