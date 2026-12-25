#include <catch2/catch_test_macros.hpp>

#include "TestCompat.hpp"

#include <expected>
#include <filesystem>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "TempDir.hpp"

import cmd;
import project;
import core;
import ui;

namespace {

using project::Config;
using project::Project;
using cup::test::TempDir;

// Restores a mutable global (an overridable hook) to its prior value when the
// test ends, mirroring releases_test.cpp's ScopedOverride.
template <typename T>
class ScopedOverride {
public:
    ScopedOverride(T& slot, T value) : slot_(slot), previous_(slot) { slot_ = std::move(value); }
    ~ScopedOverride() { slot_ = std::move(previous_); }
    ScopedOverride(const ScopedOverride&) = delete;
    ScopedOverride& operator=(const ScopedOverride&) = delete;

private:
    T& slot_;
    T previous_;
};

// Points the real stdin fd at a pipe holding keys, so ui's is_tty(kStdinFd)
// check sees "not a terminal" regardless of how the test binary was invoked.
// Mirrors ui_test.cpp's ScopedStdin.
class ScopedStdin {
public:
    explicit ScopedStdin(std::string_view keys) {
        int fds[2]{};
        REQUIRE(::pipe(fds) == 0);
        saved_ = ::dup(STDIN_FILENO);
        REQUIRE(saved_ >= 0);
        REQUIRE(::write(fds[1], keys.data(), keys.size()) == static_cast<ssize_t>(keys.size()));
        REQUIRE(::close(fds[1]) == 0);
        REQUIRE(::dup2(fds[0], STDIN_FILENO) == STDIN_FILENO);
        REQUIRE(::close(fds[0]) == 0);
    }

    ScopedStdin(const ScopedStdin&) = delete;
    ScopedStdin& operator=(const ScopedStdin&) = delete;

    ~ScopedStdin() {
        ::dup2(saved_, STDIN_FILENO);
        ::close(saved_);
    }

private:
    int saved_ = -1;
};

// Changes the process's working directory for the test's lifetime, mirroring
// Go's t.Chdir -- run_configure/run_build/.../run_clean all locate the
// project via project::find() from cwd, same as their Go originals.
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

// Records every run_command call as "name arg1 arg2 ..." and, unless told to
// fail, reports success -- the C++ analogue of helpers_test.go's
// stubRunCommand. Also stubs capture_command (cmake --version, which
// configure() shells out to for a std_module project's import-std gate) with
// a version cup's table recognises, so tests don't depend on the host's real
// CMake.
class StubRunCommand {
public:
    explicit StubRunCommand(bool fail = false)
        : fail_(fail),
          override_(core::run_command_func(),
                    core::RunCommandFunc{
                        [this](const std::filesystem::path&, std::string_view name,
                              std::span<const std::string> args)
                            -> std::expected<void, error::Error> {
                            std::string line(name);
                            for (const auto& arg : args) {
                                line += ' ';
                                line += arg;
                            }
                            calls_.push_back(std::move(line));
                            if (fail_) {
                                return std::unexpected(error::Error("stubbed failure"));
                            }
                            return {};
                        }}),
          capture_override_(core::capture_command_func(),
                             core::CaptureCommandFunc{
                                 [this](const std::filesystem::path&, std::string_view,
                                       std::span<const std::string>)
                                     -> std::expected<std::string, error::Error> {
                                     if (fail_) {
                                         return std::unexpected(error::Error("stubbed failure"));
                                     }
                                     return std::string(capture_version_);
                                 }}) {}

    [[nodiscard]] const std::vector<std::string>& calls() const { return calls_; }

    // Lets a test point capture_command (i.e. `cmake --version`) at a
    // specific release, to exercise resolve_import_std_gate's unknown-version
    // path.
    void set_capture_version(std::string_view version) { capture_version_ = version; }

private:
    bool fail_;
    std::vector<std::string> calls_;
    std::string capture_version_ = "cmake version 4.2.3\n";
    ScopedOverride<core::RunCommandFunc> override_;
    ScopedOverride<core::CaptureCommandFunc> capture_override_;
};

// Writes a minimal cup.toml under dir so project::find() (cwd-based, exactly
// like its Go original) can locate it. tool selects cmake ("") or make.
Project make_project(const TempDir& dir, std::string_view tool = "") {
    Config cfg{.name = "demo", .cpp_standard = 23, .build_tool = std::string(tool)};
    REQUIRE(project::write_config(dir.path(), cfg).has_value());
    return Project{dir.path(), cfg};
}

}

TEST_CASE("parse_mode defaults to Debug and only consumes a recognised mode token",
          "[cmd][parse_mode]") {
    using cmd::parse_mode;

    {
        const std::vector<std::string> args;
        const auto [mode, rest] = parse_mode(args);
        REQUIRE(mode == "Debug");
        REQUIRE(rest.empty());
    }
    {
        const std::vector<std::string> args{"Release"};
        const auto [mode, rest] = parse_mode(args);
        REQUIRE(mode == "Release");
        REQUIRE(rest.empty());
    }
    {
        const std::vector<std::string> args{"Coverage", "app"};
        const auto [mode, rest] = parse_mode(args);
        REQUIRE(mode == "Coverage");
        REQUIRE(rest.size() == 1);
        REQUIRE(rest[0] == "app");
    }
    {
        // A non-mode first token is left in place rather than consumed.
        const std::vector<std::string> args{"app"};
        const auto [mode, rest] = parse_mode(args);
        REQUIRE(mode == "Debug");
        REQUIRE(rest.size() == 1);
        REQUIRE(rest[0] == "app");
    }
}

TEST_CASE("parse_mode recognises the sanitizer modes", "[cmd][parse_mode][sanitizer]") {
    for (const std::string mode : {"Asan", "Tsan"}) {
        const std::vector<std::string> args{mode, "app"};
        const auto [parsed, rest] = cmd::parse_mode(args);
        REQUIRE(parsed == mode);
        REQUIRE(rest.size() == 1);
    }
}

TEST_CASE("configure passes the sanitizer flags to CMake, and only in the sanitizer modes",
          "[cmd][configure][sanitizer]") {
    const TempDir dir;
    const Project proj = make_project(dir);
    const StubRunCommand stub;

    REQUIRE(cmd::configure(proj, "Asan").has_value());
    REQUIRE(cmd::configure(proj, "Tsan").has_value());
    REQUIRE(cmd::configure(proj, "Debug").has_value());

    REQUIRE(stub.calls().size() == 3);
    const std::string& asan = stub.calls()[0];
    REQUIRE(asan.contains("-DCMAKE_BUILD_TYPE=Asan"));
    REQUIRE(asan.contains("-DCMAKE_C_FLAGS_ASAN=-O1"));
    REQUIRE(asan.contains("-DCMAKE_CXX_FLAGS_ASAN=-O1"));
    REQUIRE(asan.contains("-fsanitize=address,undefined"));
    REQUIRE(asan.contains("-fno-sanitize-recover=all"));
    const std::string& tsan = stub.calls()[1];
    REQUIRE(tsan.contains("-DCMAKE_CXX_FLAGS_TSAN=-O1"));
    REQUIRE(tsan.contains("-fsanitize=thread"));
    REQUIRE_FALSE(tsan.contains("address"));
    REQUIRE_FALSE(stub.calls()[2].contains("-fsanitize"));
}

TEST_CASE("only a modules project traps the UBSan checks GCC cannot write into a module",
          "[cmd][configure][sanitizer]") {
    const TempDir dir;
    Project proj = make_project(dir);
    const StubRunCommand stub;

    REQUIRE(cmd::configure(proj, "Asan").has_value());
    REQUIRE(cmd::configure(proj, "Tsan").has_value());
    proj.config.cpp_standard = 17;
    REQUIRE(cmd::configure(proj, "Asan").has_value());

    REQUIRE(stub.calls()[0].contains("-fsanitize-trap="));
    REQUIRE_FALSE(stub.calls()[1].contains("-fsanitize-trap="));
    REQUIRE_FALSE(stub.calls()[2].contains("-fsanitize-trap="));
}

TEST_CASE("the sanitizer modes under Make", "[cmd][make][sanitizer]") {
    const TempDir dir;
    const Project proj = make_project(dir, "make");
    const ScopedCwd cwd(dir.path());
    const StubRunCommand stub;

    SECTION("a cup Makefile gets the flags on the command line") {
        dir.write("Makefile", "CXXFLAGS := $(CXXFLAGS_$(MODE))\n");
        REQUIRE(cmd::build(proj, "Asan").has_value());
        REQUIRE(cmd::run_test(std::vector<std::string>{"Tsan"}).has_value());
        REQUIRE(stub.calls().size() == 2);
        REQUIRE(stub.calls()[0].starts_with("make MODE=Asan CXXFLAGS_Asan=-O1"));
        REQUIRE(stub.calls()[1].starts_with("make MODE=Tsan CXXFLAGS_Tsan=-O1"));
        REQUIRE(stub.calls()[1].ends_with("-fsanitize=thread test"));
    }

    SECTION("flags the Makefile defines itself are left alone") {
        dir.write("Makefile", "CXXFLAGS_Asan := -fsanitize=address\n"
                              "CXXFLAGS := $(CXXFLAGS_$(MODE))\n");
        REQUIRE(cmd::build(proj, "Asan").has_value());
        REQUIRE(stub.calls() == std::vector<std::string>{"make MODE=Asan"});
    }

    SECTION("a Makefile handling the mode its own way only gets MODE") {
        dir.write("Makefile", "ifeq ($(MODE),Asan)\nCXXFLAGS += -fsanitize=address\nendif\n");
        REQUIRE(cmd::build(proj, "Asan").has_value());
        REQUIRE(stub.calls() == std::vector<std::string>{"make MODE=Asan"});
    }

    SECTION("a Makefile that would ignore the mode is refused, not built uninstrumented") {
        dir.write("Makefile", "all:\n\tc++ main.cpp\n");
        const auto built = cmd::build(proj, "Asan");
        REQUIRE_FALSE(built.has_value());
        REQUIRE(built.error().message().contains("the Makefile has no Asan mode"));
        REQUIRE_FALSE(cmd::run_test(std::vector<std::string>{"Tsan"}).has_value());
        REQUIRE(stub.calls().empty());
        REQUIRE(cmd::build(proj, "Release").has_value());
    }
}

TEST_CASE("build_dir joins root, build, and the mode", "[cmd][build_dir]") {
    const TempDir dir;
    const Project proj = make_project(dir);
    REQUIRE(cmd::build_dir(proj, "Release") == dir.path() / "build" / "Release");
}

TEST_CASE("resolve_app", "[cmd][resolve_app]") {
    const TempDir dir;
    const Project proj = make_project(dir);

    SECTION("no apps is an error") {
        // No `return` here: Catch2 documents that returning out of a SECTION
        // corrupts its section-tracking, silently skipping the sibling
        // SECTIONs below on every subsequent re-entry of this TEST_CASE (that
        // is exactly what happened here until this fix — the other three
        // sections never ran).
        const auto resolved = cmd::resolve_app(proj, {});
        REQUIRE_FALSE(resolved.has_value());
        REQUIRE(resolved.error().message() == "no apps to run (add one with `cup add app`)");
    }

    std::filesystem::create_directories(proj.src() / "apps" / "greeter");

    SECTION("one app, no explicit name -> that app; a leading -- separates program args") {
        const auto resolved = cmd::resolve_app(proj, std::vector<std::string>{"--", "-v"});
        REQUIRE(resolved.has_value());
        REQUIRE(resolved->first == "greeter");
        REQUIRE(resolved->second == std::vector<std::string>{"-v"});
    }

    SECTION("an explicit leading name is taken as the app") {
        const auto resolved = cmd::resolve_app(proj, std::vector<std::string>{"greeter"});
        REQUIRE(resolved.has_value());
        REQUIRE(resolved->first == "greeter");
        REQUIRE(resolved->second.empty());
    }

    SECTION("an explicit unknown name is rejected before building") {
        const auto resolved =
            cmd::resolve_app(proj, std::vector<std::string>{"not_a_real_app"});
        REQUIRE_FALSE(resolved.has_value());
        REQUIRE(resolved.error().message() ==
                "no such app \"not_a_real_app\" (available: greeter)");
    }

    SECTION("two apps, no name -> prompted; a numbered answer off a terminal picks by index") {
        std::filesystem::create_directories(proj.src() / "apps" / "other");

        const ScopedStdin not_a_terminal("");
        std::istringstream in("2\n");
        const ui::ScopedInput scoped(in);

        const auto resolved = cmd::resolve_app(proj, {});
        REQUIRE(resolved.has_value());
        REQUIRE((resolved->first == "greeter" || resolved->first == "other"));
    }

    SECTION("two apps, no name, EOF on the picker -> abort") {
        std::filesystem::create_directories(proj.src() / "apps" / "other");

        const ScopedStdin not_a_terminal("");
        std::istringstream in("");
        const ui::ScopedInput scoped(in);

        const auto resolved = cmd::resolve_app(proj, {});
        REQUIRE_FALSE(resolved.has_value());
    }
}

TEST_CASE("run_clean removes build/ and reports success outside a build tree",
          "[cmd][clean]") {
    const TempDir dir;
    make_project(dir);
    std::filesystem::create_directories(dir.path() / "build" / "Debug");
    const ScopedCwd cwd(dir.path());

    const auto result = cmd::run_clean({});
    REQUIRE(result.has_value());
    REQUIRE_FALSE(std::filesystem::exists(dir.path() / "build"));
}

TEST_CASE("run_clean outside a project reports project::find's error", "[cmd][clean]") {
    const TempDir dir;
    const ScopedCwd cwd(dir.path());

    const auto result = cmd::run_clean({});
    REQUIRE_FALSE(result.has_value());
}

// A read-only build/ blocks remove_all from unlinking its children, giving
// run_clean a real (not simulated) filesystem error to propagate. Permissions
// are restored before the TempDir's own destructor runs, or its best-effort
// remove_all silently leaves the directory behind under /tmp. Root ignores
// the bits, and Windows has no read-only directory that stops its children
// being deleted, so neither has anything to exercise here.
TEST_CASE("run_clean reports a real filesystem removal failure", "[cmd][clean]") {
    if (!cup::test::permission_bits_enforced()) {
        SKIP("permission bits don't stop removal here (root, or Windows)");
    }
    const TempDir dir;
    make_project(dir);
    dir.write("build/Debug/marker", "x");
    const ScopedCwd cwd(dir.path());

    std::filesystem::permissions(dir.path() / "build", std::filesystem::perms{0555});
    const auto result = cmd::run_clean({});
    std::filesystem::permissions(dir.path() / "build", std::filesystem::perms{0755});

    REQUIRE_FALSE(result.has_value());
}

TEST_CASE("run_configure, run_build, run_test and run_run all report project::find's error "
          "outside a project",
          "[cmd]") {
    const TempDir dir;
    const ScopedCwd cwd(dir.path());

    REQUIRE_FALSE(cmd::run_configure({}).has_value());
    REQUIRE_FALSE(cmd::run_build({}).has_value());
    REQUIRE_FALSE(cmd::run_test({}).has_value());
    REQUIRE_FALSE(cmd::run_run({}).has_value());
}

TEST_CASE("run_build/run_configure/run_test/run_rebuild/run_retest reject unexpected "
          "trailing arguments",
          "[cmd][build][configure][test][rebuild][retest]") {
    const TempDir dir;
    make_project(dir);
    const ScopedCwd cwd(dir.path());
    StubRunCommand stub;

    const std::vector<std::string> args{"Debug", "--bogus-flag"};

    const auto configured = cmd::run_configure(args);
    REQUIRE_FALSE(configured.has_value());
    REQUIRE(configured.error().message() == "unexpected argument(s): --bogus-flag");

    const auto built = cmd::run_build(args);
    REQUIRE_FALSE(built.has_value());
    REQUIRE(built.error().message() == "unexpected argument(s): --bogus-flag");

    const auto tested = cmd::run_test(args);
    REQUIRE_FALSE(tested.has_value());
    REQUIRE(tested.error().message() == "unexpected argument(s): --bogus-flag");

    const auto rebuilt = cmd::run_rebuild(args);
    REQUIRE_FALSE(rebuilt.has_value());
    REQUIRE(rebuilt.error().message() == "unexpected argument(s): --bogus-flag");

    const auto retested = cmd::run_retest(args);
    REQUIRE_FALSE(retested.has_value());
    REQUIRE(retested.error().message() == "unexpected argument(s): --bogus-flag");

    // None of the rejected calls should have reached the shell.
    REQUIRE(stub.calls().empty());
}

TEST_CASE("run_rebuild and run_retest propagate a real clean failure instead of building",
          "[cmd][rebuild][retest]") {
    if (!cup::test::permission_bits_enforced()) {
        SKIP("permission bits don't stop removal here (root, or Windows)");
    }
    const TempDir dir;
    make_project(dir, "make");
    dir.write("build/Debug/marker", "x");
    const ScopedCwd cwd(dir.path());
    StubRunCommand stub;

    std::filesystem::permissions(dir.path() / "build", std::filesystem::perms{0555});
    const auto rebuilt = cmd::run_rebuild({});
    const auto retested = cmd::run_retest({});
    std::filesystem::permissions(dir.path() / "build", std::filesystem::perms{0755});

    REQUIRE_FALSE(rebuilt.has_value());
    REQUIRE_FALSE(retested.has_value());
    // Neither reached make: the clean failure short-circuited both.
    REQUIRE(stub.calls().empty());
}

TEST_CASE("run_build, run_test and run_run propagate a real cmake configure failure",
          "[cmd][build][test][run]") {
    const TempDir dir;
    make_project(dir);
    std::filesystem::create_directories(dir.path() / "src" / "apps" / "greeter");
    const ScopedCwd cwd(dir.path());
    StubRunCommand stub(/*fail=*/true);

    REQUIRE_FALSE(cmd::run_build({}).has_value());
    REQUIRE_FALSE(cmd::run_test({}).has_value());
    REQUIRE_FALSE(cmd::run_run({}).has_value());
}

TEST_CASE("run_build dispatches straight to make for a make project", "[cmd][build][make]") {
    const TempDir dir;
    make_project(dir, "make");
    const ScopedCwd cwd(dir.path());
    StubRunCommand stub;

    const auto result = cmd::run_build({});
    REQUIRE(result.has_value());
    REQUIRE(stub.calls() == std::vector<std::string>{"make MODE=Debug"});
}

TEST_CASE("run_test dispatches straight to make for a make project", "[cmd][test][make]") {
    const TempDir dir;
    make_project(dir, "make");
    const ScopedCwd cwd(dir.path());
    StubRunCommand stub;

    const auto result = cmd::run_test(std::vector<std::string>{"Release"});
    REQUIRE(result.has_value());
    REQUIRE(stub.calls() == std::vector<std::string>{"make MODE=Release test"});
}

TEST_CASE("run_build configures then builds a cmake project", "[cmd][build][cmake]") {
    const TempDir dir;
    make_project(dir);
    const ScopedCwd cwd(dir.path());
    StubRunCommand stub;

    const auto result = cmd::run_build({});
    REQUIRE(result.has_value());
    REQUIRE(stub.calls().size() == 2);
    REQUIRE(stub.calls()[0].starts_with("cmake -G Ninja -DCMAKE_BUILD_TYPE=Debug"));
    REQUIRE(stub.calls()[1] == "cmake --build " + (dir.path() / "build" / "Debug").string());
}

TEST_CASE("run_configure generates the CMake build system directly, without building",
          "[cmd][configure][cmake]") {
    const TempDir dir;
    make_project(dir);
    const ScopedCwd cwd(dir.path());
    StubRunCommand stub;

    const auto result = cmd::run_configure(std::vector<std::string>{"Release"});
    REQUIRE(result.has_value());
    REQUIRE(stub.calls().size() == 1);
    REQUIRE(stub.calls()[0].starts_with("cmake -G Ninja -DCMAKE_BUILD_TYPE=Release"));
}

TEST_CASE("import_std_gate_uuid resolves known CMake releases and rejects the rest",
          "[cmd][configure][cmake][import_std]") {
    using cmd::import_std_gate_uuid;

    SECTION("versions cup's table carries") {
        REQUIRE(import_std_gate_uuid("cmake version 3.30.0\n...") ==
                "0e5b6991-d74f-4b3d-a41c-cf096e0b2508");
        REQUIRE(import_std_gate_uuid("cmake version 4.2.3\n...") ==
                "d0edc3af-4c50-42ea-a356-e2862fe7a444");
        REQUIRE(import_std_gate_uuid("cmake version 4.4.0\n...") ==
                "f35a9ac6-8463-4d38-8eec-5d6008153e7d");
    }
    SECTION("a release cup hasn't been updated for") {
        REQUIRE_FALSE(import_std_gate_uuid("cmake version 99.9.9\n...").has_value());
    }
    SECTION("unparsable text") {
        REQUIRE_FALSE(import_std_gate_uuid("").has_value());
        REQUIRE_FALSE(import_std_gate_uuid("not cmake output").has_value());
        // The marker is present but the version that follows doesn't parse:
        // no major digits, and major digits with no "." separator.
        REQUIRE_FALSE(import_std_gate_uuid("cmake version abc").has_value());
        REQUIRE_FALSE(import_std_gate_uuid("cmake version 4").has_value());
        REQUIRE_FALSE(import_std_gate_uuid("cmake version 4\n").has_value());
        // A "." with no minor digits after it.
        REQUIRE_FALSE(import_std_gate_uuid("cmake version 4.").has_value());
        REQUIRE_FALSE(import_std_gate_uuid("cmake version 4.abc").has_value());
    }
}

TEST_CASE("run_configure supplies the installed CMake's import-std gate for a std_module project",
          "[cmd][configure][cmake][import_std]") {
    const TempDir dir;
    const Config cfg{.name = "demo", .cpp_standard = 23, .std_module = true};
    REQUIRE(project::write_config(dir.path(), cfg).has_value());
    const ScopedCwd cwd(dir.path());
    StubRunCommand stub;
    stub.set_capture_version("cmake version 4.4.1\n");

    const auto result = cmd::run_configure(std::vector<std::string>{"Release"});
    REQUIRE(result.has_value());
    REQUIRE(stub.calls().size() == 1);
    REQUIRE(stub.calls()[0].find("-DCMAKE_EXPERIMENTAL_CXX_IMPORT_STD=f35a9ac6-8463-4d38-8eec-"
                                  "5d6008153e7d") != std::string::npos);
}

TEST_CASE("run_configure fails clearly for a CMake release cup doesn't recognise",
          "[cmd][configure][cmake][import_std]") {
    const TempDir dir;
    const Config cfg{.name = "demo", .cpp_standard = 23, .std_module = true};
    REQUIRE(project::write_config(dir.path(), cfg).has_value());
    const ScopedCwd cwd(dir.path());
    StubRunCommand stub;
    stub.set_capture_version("cmake version 99.9.9\n");

    const auto result = cmd::run_configure(std::vector<std::string>{"Release"});
    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error().message().find("import std") != std::string::npos);
    // Failed before ever invoking cmake for the real configure.
    REQUIRE(stub.calls().empty());
}

TEST_CASE("run_configure propagates a failure to probe cmake --version itself",
          "[cmd][configure][cmake][import_std]") {
    const TempDir dir;
    const Config cfg{.name = "demo", .cpp_standard = 23, .std_module = true};
    REQUIRE(project::write_config(dir.path(), cfg).has_value());
    const ScopedCwd cwd(dir.path());
    StubRunCommand stub(/*fail=*/true);

    const auto result = cmd::run_configure(std::vector<std::string>{"Release"});
    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error().message() == "stubbed failure");
}

TEST_CASE("run_configure never probes CMake's version for a std_module = false project",
          "[cmd][configure][cmake][import_std]") {
    const TempDir dir;
    const Config cfg{.name = "demo", .cpp_standard = 23, .std_module = false};
    REQUIRE(project::write_config(dir.path(), cfg).has_value());
    const ScopedCwd cwd(dir.path());
    StubRunCommand stub;
    stub.set_capture_version("cmake version 99.9.9\n");  // would fail resolution if ever probed

    const auto result = cmd::run_configure(std::vector<std::string>{"Release"});
    REQUIRE(result.has_value());
    REQUIRE(stub.calls().size() == 1);
    REQUIRE(stub.calls()[0].find("CMAKE_EXPERIMENTAL_CXX_IMPORT_STD") == std::string::npos);
}

TEST_CASE("run_configure is a no-op for a make project", "[cmd][configure][make]") {
    const TempDir dir;
    make_project(dir, "make");
    const ScopedCwd cwd(dir.path());
    StubRunCommand stub;

    const auto result = cmd::run_configure({});
    REQUIRE(result.has_value());
    REQUIRE(stub.calls().empty());
}

TEST_CASE("run_test configures, builds, then runs ctest for a cmake project",
          "[cmd][test][cmake]") {
    const TempDir dir;
    make_project(dir);
    const ScopedCwd cwd(dir.path());
    StubRunCommand stub;

    const auto result = cmd::run_test({});
    REQUIRE(result.has_value());
    REQUIRE(stub.calls().size() == 3);
    REQUIRE(stub.calls()[0].starts_with("cmake -G Ninja -DCMAKE_BUILD_TYPE=Debug"));
    REQUIRE(stub.calls()[1] == "cmake --build " + (dir.path() / "build" / "Debug").string());
    REQUIRE(stub.calls()[2] == "ctest --test-dir " + (dir.path() / "build" / "Debug").string() +
                                   " --output-on-failure");
}

TEST_CASE("run_retest cleans then tests", "[cmd][retest]") {
    const TempDir dir;
    make_project(dir, "make");
    std::filesystem::create_directories(dir.path() / "build" / "Debug");
    const ScopedCwd cwd(dir.path());
    StubRunCommand stub;

    const auto result = cmd::run_retest({});
    REQUIRE(result.has_value());
    REQUIRE_FALSE(std::filesystem::exists(dir.path() / "build" / "Debug"));
    REQUIRE(stub.calls() == std::vector<std::string>{"make MODE=Debug test"});
}

TEST_CASE("run_rebuild cleans then builds", "[cmd][rebuild]") {
    const TempDir dir;
    make_project(dir, "make");
    std::filesystem::create_directories(dir.path() / "build" / "Debug");
    const ScopedCwd cwd(dir.path());
    StubRunCommand stub;

    const auto result = cmd::run_rebuild({});
    REQUIRE(result.has_value());
    REQUIRE_FALSE(std::filesystem::exists(dir.path() / "build" / "Debug"));
    REQUIRE(stub.calls() == std::vector<std::string>{"make MODE=Debug"});
}

TEST_CASE("run_run resolves the app, builds, then runs the binary", "[cmd][run]") {
    const TempDir dir;
    make_project(dir, "make");
    std::filesystem::create_directories(dir.path() / "src" / "apps" / "greeter");
    const ScopedCwd cwd(dir.path());
    StubRunCommand stub;

    const auto result = cmd::run_run(std::vector<std::string>{"--", "-v"});
    REQUIRE(result.has_value());
    REQUIRE(stub.calls().size() == 2);
    REQUIRE(stub.calls()[0] == "make MODE=Debug");
    REQUIRE(stub.calls()[1] ==
            (dir.path() / "build" / "Debug" / "bin" /
                              ("greeter" + std::string(core::exe_suffix())))
                                     .string() +
                                 " -v");
}

TEST_CASE("app_binary finds an adopted CMake project's app in its default location",
          "[cmd][run]") {
    const TempDir dir;
    const Project proj = make_project(dir);
    const std::string file = "greeter" + std::string(core::exe_suffix());
    const auto bin = dir.path() / "build" / "Debug" / "bin" / file;
    const auto in_tree = dir.path() / "build" / "Debug" / "src" / "apps" / "greeter" / file;

    // Nothing built yet: the conventional bin/ path, for the error message.
    REQUIRE(cmd::app_binary(proj, "Debug", "greeter") == bin);

    // A project `cup init` adopted sets no CMAKE_RUNTIME_OUTPUT_DIRECTORY.
    dir.write(in_tree.lexically_relative(dir.path()), "");
    REQUIRE(cmd::app_binary(proj, "Debug", "greeter") == in_tree);

    // bin/ wins whenever it holds the binary.
    dir.write(bin.lexically_relative(dir.path()), "");
    REQUIRE(cmd::app_binary(proj, "Debug", "greeter") == bin);
}

TEST_CASE("run_run rejects an unknown explicit app name before building", "[cmd][run]") {
    const TempDir dir;
    make_project(dir, "make");
    std::filesystem::create_directories(dir.path() / "src" / "apps" / "greeter");
    const ScopedCwd cwd(dir.path());
    StubRunCommand stub;

    const auto result = cmd::run_run(std::vector<std::string>{"not_a_real_app"});
    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error().message() == "no such app \"not_a_real_app\" (available: greeter)");
    REQUIRE(stub.calls().empty());
}

TEST_CASE("commands lists the ported commands in cup's order", "[cmd][dispatch]") {
    const auto cmds = cmd::commands();
    const std::vector<std::string> names{
        "new",     "init",      "add",       "configure",  "build",       "rebuild",   "run",      "test",
        "retest",  "format",    "clean",     "template",  "completion", "compiler",    "docker",
        "register", "unregister", "link", "unlink"};
    REQUIRE(cmds.size() == names.size());
    for (std::size_t i = 0; i < names.size(); ++i) {
        REQUIRE(cmds[i].name == names[i]);
        REQUIRE_FALSE(cmds[i].summary.empty());
        REQUIRE(static_cast<bool>(cmds[i].run));
    }
}
