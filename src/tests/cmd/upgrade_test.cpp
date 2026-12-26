#include <catch2/catch_test_macros.hpp>

#include <expected>
#include <filesystem>
#include <fstream>
#include <functional>
#include <ios>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "TempDir.hpp"

import cmd;
import project;
import core;
import error;

// `cup upgrade`: which targets it accepts, what it rewrites, and that a project
// which does not build with the new standard is left exactly as it was. The
// builds themselves are stubbed here; upgrade.bats runs real ones.

namespace {

using cup::test::TempDir;
using project::Config;
using project::Project;

using Args = std::vector<std::string>;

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

std::string read(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// Stands in for every build command: records it, runs probe (to look at the
// staged copy while it exists), and reports success or failure.
class StubBuild {
public:
    explicit StubBuild(bool fail = false, std::function<void()> probe = {})
        : previous_(core::run_command_func()) {
        core::run_command_func() = [this, fail, probe = std::move(probe)](
                                       const std::filesystem::path& dir, std::string_view name,
                                       std::span<const std::string> args)
            -> std::expected<void, error::Error> {
            std::string line(name);
            for (const auto& arg : args) {
                line += ' ' + arg;
            }
            calls_.push_back(std::move(line));
            dirs_.push_back(dir);
            if (probe) {
                probe();
            }
            if (fail) {
                return std::unexpected(error::Error("stubbed failure"));
            }
            return {};
        };
    }
    ~StubBuild() { core::run_command_func() = previous_; }
    StubBuild(const StubBuild&) = delete;
    StubBuild& operator=(const StubBuild&) = delete;

    [[nodiscard]] const std::vector<std::string>& calls() const { return calls_; }
    [[nodiscard]] const std::vector<std::filesystem::path>& dirs() const { return dirs_; }

private:
    core::RunCommandFunc previous_;
    std::vector<std::string> calls_;
    std::vector<std::filesystem::path> dirs_;
};

constexpr std::string_view kRootCMake =
    "project(demo)\n# was: set(CMAKE_CXX_STANDARD 11)\nset(CMAKE_CXX_STANDARD 14)\n";
constexpr std::string_view kLibCMake = "target_compile_features(lib PUBLIC cxx_std_14)\n";
constexpr std::string_view kMakefile = "CXXFLAGS := -std=c++14 -Wall\n";

Config cmake_config(int std) {
    return Config{.name = "demo", .cpp_standard = std, .build_tool = "cmake"};
}

Project make_cmake_project(const TempDir& dir, const Config& cfg = cmake_config(14)) {
    REQUIRE(project::write_config(dir.path(), cfg).has_value());
    dir.write("CMakeLists.txt", kRootCMake);
    dir.write("src/libs/lib/CMakeLists.txt", kLibCMake);
    dir.write("third_party/dep/CMakeLists.txt", kLibCMake);
    return Project{dir.path(), cfg};
}

Project make_make_project(const TempDir& dir) {
    Config cfg = cmake_config(14);
    cfg.build_tool = "make";
    REQUIRE(project::write_config(dir.path(), cfg).has_value());
    dir.write("Makefile", kMakefile);
    return Project{dir.path(), cfg};
}

std::string refusal(const Config& cfg, int target) {
    const auto checked = cmd::check_upgrade_target(cfg, target);
    REQUIRE_FALSE(checked.has_value());
    return checked.error().message();
}

}  // namespace

TEST_CASE("upgrade_choices stays above the current standard and within its family",
          "[cmd][upgrade]") {
    REQUIRE(cmd::upgrade_choices(11) == std::vector<int>{17, 14});
    REQUIRE(cmd::upgrade_choices(14) == std::vector<int>{17});
    REQUIRE(cmd::upgrade_choices(17).empty());
    REQUIRE(cmd::upgrade_choices(20) == std::vector<int>{23});
    REQUIRE(cmd::upgrade_choices(23).empty());
}

TEST_CASE("check_upgrade_target refuses same, older and other-family standards",
          "[cmd][upgrade]") {
    REQUIRE(cmd::check_upgrade_target(cmake_config(11), 17).has_value());
    REQUIRE(cmd::check_upgrade_target(cmake_config(20), 23).has_value());
    REQUIRE(refusal(cmake_config(17), 17).contains("already on c++17"));
    REQUIRE(refusal(cmake_config(17), 14).contains("does not downgrade"));
    REQUIRE(refusal(cmake_config(17), 20).contains("C++ modules"));
    REQUIRE(refusal(cmake_config(11), 23).contains("C++ modules"));
}

TEST_CASE("check_upgrade_target names the compiler floors a standard needs", "[cmd][upgrade]") {
    Config cfg = cmake_config(14);
    cfg.compiler = project::make_compiler_config(5, 4);
    const std::string both = refusal(cfg, 17);
    REQUIRE(both.contains("gcc >= 7"));
    REQUIRE(both.contains("clang >= 5"));

    cfg.compiler = project::make_compiler_config(7, 0);  // clang not pinned: nothing to violate
    REQUIRE(cmd::check_upgrade_target(cfg, 17).has_value());

    // C++23 needs GCC 15 for `import std;`, GCC 14 without it.
    cfg = cmake_config(20);
    cfg.compiler = project::make_compiler_config(13, 0);
    REQUIRE(refusal(cfg, 23).contains("gcc >= 14"));
    cfg.compiler = project::make_compiler_config(14, 0);
    REQUIRE(cmd::check_upgrade_target(cfg, 23).has_value());
    cfg.std_module = true;
    REQUIRE(refusal(cfg, 23).contains("gcc >= 15"));
}

TEST_CASE("raise_cmake_standard raises every older standard outside comments", "[cmd][upgrade]") {
    REQUIRE(cmd::raise_cmake_standard("set(CMAKE_CXX_STANDARD 14)  # not 14\n"
                                      "set_target_properties(a PROPERTIES CXX_STANDARD\n  \"11\")\n"
                                      "target_compile_features(a PUBLIC cxx_std_14)\n"
                                      "add_compile_options(-std=gnu++1y)\n"
                                      "# set(CMAKE_CXX_STANDARD 14)\n"
                                      "target_compile_features(b PUBLIC cxx_std_20)\n",
                                      17) ==
            "set(CMAKE_CXX_STANDARD 17)  # not 14\n"
            "set_target_properties(a PROPERTIES CXX_STANDARD\n  \"17\")\n"
            "target_compile_features(a PUBLIC cxx_std_17)\n"
            "add_compile_options(-std=gnu++17)\n"
            "# set(CMAKE_CXX_STANDARD 14)\n"
            "target_compile_features(b PUBLIC cxx_std_20)\n");
}

TEST_CASE("run_upgrade moves a CMake project once its copy has built", "[cmd][upgrade]") {
    const TempDir dir;
    make_cmake_project(dir);
    const ScopedCwd cwd(dir.path());
    const auto staged = std::filesystem::current_path() / "build" / "cup-upgrade";
    const StubBuild stub(false, [&] {
        // The new standard is in the copy only while it is being verified.
        REQUIRE(read(staged / "CMakeLists.txt").contains("set(CMAKE_CXX_STANDARD 17)"));
        REQUIRE(read(staged / "cup.toml").contains("cpp_standard = 17"));
        REQUIRE(read("CMakeLists.txt") == kRootCMake);
        REQUIRE(read("cup.toml").contains("cpp_standard = 14"));
    });

    REQUIRE(cmd::run_upgrade(Args{"17"}).has_value());

    REQUIRE(stub.calls().size() == 2);  // configure, build
    REQUIRE(stub.dirs()[0] == staged);
    REQUIRE(read("cup.toml").contains("cpp_standard = 17"));
    REQUIRE(read("CMakeLists.txt") ==
            "project(demo)\n# was: set(CMAKE_CXX_STANDARD 11)\nset(CMAKE_CXX_STANDARD 17)\n");
    REQUIRE(read("src/libs/lib/CMakeLists.txt").contains("cxx_std_17"));
    REQUIRE(read("third_party/dep/CMakeLists.txt") == kLibCMake);
    REQUIRE_FALSE(std::filesystem::exists("build"));
}

TEST_CASE("run_upgrade leaves the project untouched when the build fails", "[cmd][upgrade]") {
    const TempDir dir;
    make_cmake_project(dir);
    dir.write("build/Debug/kept", "x");
    const ScopedCwd cwd(dir.path());
    const std::string toml = read("cup.toml");
    const StubBuild stub(true);

    REQUIRE_FALSE(cmd::run_upgrade(Args{"17"}).has_value());

    REQUIRE(stub.calls().size() == 1);
    REQUIRE(read("cup.toml") == toml);
    REQUIRE(read("CMakeLists.txt") == kRootCMake);
    REQUIRE(read("src/libs/lib/CMakeLists.txt") == kLibCMake);
    REQUIRE(std::filesystem::exists("build/Debug/kept"));
    REQUIRE_FALSE(std::filesystem::exists("build/cup-upgrade"));
}

TEST_CASE("run_upgrade does not write through a symlinked build file when the build fails",
          "[cmd][upgrade]") {
    const TempDir dir;
    make_cmake_project(dir);
    // Absolute, so the link in the staged copy still points at the original.
    const auto original = dir.path() / "shared" / "lib.cmake";
    dir.write("shared/lib.cmake", kLibCMake);
    const auto link = dir.path() / "src/libs/lib/CMakeLists.txt";
    std::filesystem::remove(link);
    std::error_code ec;
    std::filesystem::create_symlink(original, link, ec);
    if (ec) {
        SKIP("cannot create a symlink here: " << ec.message());
    }
    const ScopedCwd cwd(dir.path());
    const StubBuild stub(true);

    REQUIRE_FALSE(cmd::run_upgrade(Args{"17"}).has_value());

    REQUIRE(stub.calls().size() == 1);
    REQUIRE(read(original) == kLibCMake);
    REQUIRE(std::filesystem::is_symlink(link));
}

TEST_CASE("run_upgrade builds in the project's Docker image when it has one", "[cmd][upgrade]") {
    const TempDir dir;
    Config cfg = cmake_config(14);
    cfg.docker.images = {project::DockerImage{.name = "demo", .base = "gcc:14", .is_default = true}};
    make_cmake_project(dir, cfg);
    const ScopedCwd cwd(dir.path());
    const StubBuild stub;

    REQUIRE(cmd::run_upgrade(Args{"c++17"}).has_value());

    REQUIRE(stub.calls().size() == 2);
    REQUIRE(stub.calls()[0].starts_with("docker build -t demo:latest"));
    REQUIRE(stub.calls()[1].starts_with("docker run --rm"));
    REQUIRE(stub.calls()[1].contains("cup-upgrade:/work:ro"));
}

TEST_CASE("run_upgrade moves a Make project and drops its stale objects",
          "[cmd][upgrade][make]") {
    const TempDir dir;
    make_make_project(dir);
    dir.write("build/Release/obj/a.o", "x");
    dir.write("build/other", "x");
    const ScopedCwd cwd(dir.path());
    const StubBuild stub;

    REQUIRE(cmd::run_upgrade(Args{"17"}).has_value());

    REQUIRE(stub.calls() == std::vector<std::string>{"make MODE=Debug"});
    REQUIRE(read("Makefile") == "CXXFLAGS := -std=c++17 -Wall\n");
    REQUIRE(read("cup.toml").contains("cpp_standard = 17"));
    REQUIRE_FALSE(std::filesystem::exists("build/Release"));
    REQUIRE(std::filesystem::exists("build/other"));
}

TEST_CASE("run_upgrade refuses bad targets before building anything", "[cmd][upgrade]") {
    const TempDir dir;
    make_cmake_project(dir);
    const ScopedCwd cwd(dir.path());
    const std::string toml = read("cup.toml");
    const StubBuild stub;

    for (const Args& args : {Args{"14"}, Args{"11"}, Args{"20"}, Args{"26"}, Args{"17", "x"}}) {
        REQUIRE_FALSE(cmd::run_upgrade(args).has_value());
    }
    REQUIRE(stub.calls().empty());
    REQUIRE(read("cup.toml") == toml);
    REQUIRE(read("CMakeLists.txt") == kRootCMake);
}

TEST_CASE("run_upgrade without a target explains when there is nothing newer", "[cmd][upgrade]") {
    const TempDir dir;
    const ScopedCwd cwd(dir.path());
    REQUIRE(project::write_config(dir.path(), cmake_config(17)).has_value());
    const auto headers = cmd::run_upgrade({});
    REQUIRE_FALSE(headers.has_value());
    REQUIRE(headers.error().message().contains("C++ modules"));

    REQUIRE(project::write_config(dir.path(), cmake_config(23)).has_value());
    const auto newest = cmd::run_upgrade({});
    REQUIRE_FALSE(newest.has_value());
    REQUIRE(newest.error().message().contains("newest standard cup supports"));
}

TEST_CASE("plan_upgrade fails when no build file names a standard", "[cmd][upgrade]") {
    const TempDir dir;
    const Project cmake = make_cmake_project(dir);
    dir.write("CMakeLists.txt", "project(demo)\n");
    dir.write("src/libs/lib/CMakeLists.txt", "");
    REQUIRE_FALSE(cmd::plan_upgrade(cmake, 17).has_value());

    const TempDir make_dir;
    const Project make = make_make_project(make_dir);
    std::filesystem::remove(make_dir.path() / "Makefile");
    REQUIRE_FALSE(cmd::plan_upgrade(make, 17).has_value());
}

TEST_CASE("commit_upgrade refuses a file edited since the plan", "[cmd][upgrade]") {
    const TempDir dir;
    const Project proj = make_cmake_project(dir);
    const auto edits = cmd::plan_upgrade(proj, 17);
    REQUIRE(edits.has_value());
    dir.write("src/libs/lib/CMakeLists.txt", "# edited\n");

    REQUIRE_FALSE(cmd::commit_upgrade(proj, *edits).has_value());
    REQUIRE(read(dir.path() / "CMakeLists.txt") == kRootCMake);
    REQUIRE(read(dir.path() / "src/libs/lib/CMakeLists.txt") == "# edited\n");
}
