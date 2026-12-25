#include <catch2/catch_test_macros.hpp>

#include "TestCompat.hpp"

#include <algorithm>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <fstream>
#include <functional>
#include <ios>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "TempDir.hpp"

import cmd;
import project;
import scaffold;
import tmpl;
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
// Go's t.Chdir -- run_new resolves a relative project name against cwd, the
// same as its Go original.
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

// Records every run_command call as "name arg1 arg2 ..."; unless told to
// fail (optionally only for a specific program name), reports success. The
// C++ analogue of helpers_test.go's stubRunCommand.
class StubRunCommand {
public:
    explicit StubRunCommand(std::string_view fail_for = {})
        : fail_for_(fail_for),
          override_(core::run_command_func(),
                    core::RunCommandFunc{
                        [this](const std::filesystem::path&, std::string_view name,
                              std::span<const std::string> args)
                            -> std::expected<void, error::Error> {
                            std::string line(name);
                            for (const auto& a : args) {
                                line += ' ';
                                line += a;
                            }
                            calls_.push_back(line);
                            if (!fail_for_.empty() && name == fail_for_) {
                                return std::unexpected(error::Error("stubbed failure"));
                            }
                            return {};
                        }}) {}

    [[nodiscard]] const std::vector<std::string>& calls() const { return calls_; }

private:
    std::string fail_for_;
    std::vector<std::string> calls_;
    ScopedOverride<core::RunCommandFunc> override_;
};

// newest_compilers_func can only be overridden with a plain function
// pointer (no captures), so the std it should answer for is threaded
// through a file-scope variable rather than a closure.
int g_stub_newest_std = 23;
std::pair<int, int> stub_newest_compilers() { return scaffold::min_compilers(g_stub_newest_std); }

std::expected<scaffold::Tags, error::Error> stub_no_network(std::string_view) {
    return std::unexpected(error::Error("stubbed: no network in tests"));
}

// scaffold_project drives run_new to build a real project fixture under
// dir/"demo": build_tool_choice/std_choice are the 1-based numbered answers
// to run_new's first two prompts (build system, C++ standard). Compiler
// floors are stubbed to cup's own curated default for std, so both the gcc
// and clang floor prompts auto-select (a lone choice) and need no answer.
// The base image is "debian" with Docker Hub unreachable (stubbed), so the
// tag prompt falls back to its "latest" default. git init runs for real.
Project scaffold_project(const TempDir& dir, std::string_view build_tool_choice, int std,
                         std::string_view std_choice) {
    g_stub_newest_std = std;
    const ScopedOverride newest_override(scaffold::newest_compilers_func(),
                                         scaffold::NewestCompilersFunc{&stub_newest_compilers});
    const ScopedOverride tags_override(scaffold::docker_hub_tags_func(),
                                       scaffold::DockerHubTagsFunc{&stub_no_network});

    const ScopedCwd cwd(dir.path());
    const ScopedStdin not_a_terminal("");
    std::istringstream in(std::string(build_tool_choice) + "\n" + std::string(std_choice) +
                          "\n1\ndebian\n\n");
    const ui::ScopedInput scoped(in);

    auto result = cmd::run_new(std::vector<std::string>{"demo"});
    REQUIRE(result.has_value());

    auto proj = project::find_from(dir.path() / "demo");
    REQUIRE(proj.has_value());
    return *proj;
}

// index_of_kind returns the 1-based position of kind in family's available
// template kinds, for building a numbered-select feed line without hardcoding
// the corpus's kind ordering.
std::size_t index_of_kind(const std::filesystem::path& root, std::string_view family,
                          std::string_view kind) {
    const auto kinds = tmpl::kinds(root, family);
    const auto it = std::find(kinds.begin(), kinds.end(), kind);
    REQUIRE(it != kinds.end());
    return static_cast<std::size_t>(std::distance(kinds.begin(), it)) + 1;
}

bool file_contains(const std::filesystem::path& path, std::string_view needle) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return false;
    }
    const std::string content{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    return content.find(needle) != std::string::npos;
}

}

// --- new.go -----------------------------------------------------------------

TEST_CASE("resolve_project_name", "[cmd][new]") {
    SECTION("a valid name from args needs no prompt") {
        auto r = cmd::resolve_project_name(std::vector<std::string>{"myproj"});
        REQUIRE(r.has_value());
        REQUIRE(*r == "myproj");
    }
    SECTION("an invalid name from args is rejected without prompting") {
        auto r = cmd::resolve_project_name(std::vector<std::string>{"123bad"});
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().message().starts_with("project name \"123bad\""));
    }
    SECTION("no args prompts, then validates the answer") {
        const ScopedStdin not_a_terminal("");
        std::istringstream in("myproj\n");
        const ui::ScopedInput scoped(in);
        auto r = cmd::resolve_project_name({});
        REQUIRE(r.has_value());
        REQUIRE(*r == "myproj");
    }
}

TEST_CASE("standard_choices offers all standards for cmake, only the headers family for make",
          "[cmd][new]") {
    REQUIRE(cmd::standard_choices("cmake") == std::vector<int>{23, 20, 17, 14, 11});
    REQUIRE(cmd::standard_choices("make") == std::vector<int>{17, 14, 11});
}

TEST_CASE("choose_compiler_floor takes a lone choice without prompting", "[cmd][new]") {
    const std::vector<int> choices{15};
    auto r = cmd::choose_compiler_floor("gcc", choices);
    REQUIRE(r.has_value());
    REQUIRE(*r == 15);
}

TEST_CASE("choose_compiler_floor prompts, oldest first and default, among several choices",
          "[cmd][new]") {
    const ScopedStdin not_a_terminal("");
    std::istringstream in("2\n");
    const ui::ScopedInput scoped(in);
    const std::vector<int> choices{14, 15, 16};
    auto r = cmd::choose_compiler_floor("gcc", choices);
    REQUIRE(r.has_value());
    REQUIRE(*r == 15);
}

TEST_CASE("module_std_setup", "[cmd][new]") {
    SECTION("the std module: CMake's experimental import-std opt-in") {
        const Config cfg{.cpp_standard = 23, .std_module = true};
        const auto out = cmd::module_std_setup(cfg);
        REQUIRE(out.find("cmake_minimum_required(VERSION 3.30)") != std::string::npos);
        REQUIRE(out.find("CMAKE_CXX_MODULE_STD ON") != std::string::npos);
        // The gate UUID is supplied by `cup configure`/`cup build` at run time
        // (it must match the installed CMake, which the generated file can't
        // know), not baked into the committed CMakeLists.txt as a set().
        REQUIRE(out.find("set(CMAKE_EXPERIMENTAL_CXX_IMPORT_STD") == std::string::npos);
    }
    SECTION("no std module: bare version floor") {
        const Config cfg{.cpp_standard = 23, .std_module = false};
        REQUIRE(cmd::module_std_setup(cfg) ==
                "# Named modules need CMake >= 3.28.\ncmake_minimum_required(VERSION 3.28)\n");
    }
}

TEST_CASE("run_new (cmake, c++23) scaffolds a full project", "[cmd][new][end-to-end]") {
    const TempDir dir;
    const Project proj = scaffold_project(dir, "1", 23, "1");

    REQUIRE(proj.config.name == "demo");
    REQUIRE(proj.config.cpp_standard == 23);
    REQUIRE_FALSE(proj.uses_make());

    REQUIRE(file_contains(proj.root / "cup.toml", "cpp_standard = 23"));
    REQUIRE(file_contains(proj.root / "CMakeLists.txt", "demo"));
    REQUIRE(std::filesystem::exists(proj.root / ".gitignore"));
    REQUIRE(std::filesystem::exists(proj.root / "src" / "apps" / "CMakeLists.txt"));
    REQUIRE(std::filesystem::exists(proj.root / "src" / "libs" / "CMakeLists.txt"));
    REQUIRE(std::filesystem::exists(proj.root / ".git"));

    const auto* image = proj.config.docker.default_image();
    REQUIRE(image != nullptr);
    REQUIRE(image->base == "debian:latest");
    REQUIRE(file_contains(proj.root / "docker" / "demo" / "Dockerfile", "FROM debian:latest"));
    const auto workflow = proj.root / ".github" / "workflows" / "sanitizers.yml";
    REQUIRE(file_contains(workflow, "ctest --test-dir"));
    REQUIRE(file_contains(workflow, "flags: " + cmd::sanitizer_flags(proj.config, "Asan") + "\n"));
    REQUIRE(file_contains(workflow, "flags: " + cmd::sanitizer_flags(proj.config, "Tsan") + "\n"));
}

TEST_CASE("run_new (make, c++17) scaffolds a Makefile project with no CMakeLists anywhere",
          "[cmd][new][end-to-end][make]") {
    const TempDir dir;
    const Project proj = scaffold_project(dir, "2", 17, "1");

    REQUIRE(proj.uses_make());
    REQUIRE(proj.config.cpp_standard == 17);
    REQUIRE(std::filesystem::exists(proj.root / "Makefile"));
    REQUIRE(file_contains(proj.root / "Makefile", "-std=c++17"));
    REQUIRE(file_contains(proj.root / ".gitignore", "/build/"));
    REQUIRE_FALSE(std::filesystem::exists(proj.root / "CMakeLists.txt"));
    REQUIRE_FALSE(std::filesystem::exists(proj.root / "src" / "apps" / "CMakeLists.txt"));
    REQUIRE(std::filesystem::is_directory(proj.root / "src" / "libs"));
    const auto workflow = proj.root / ".github" / "workflows" / "sanitizers.yml";
    REQUIRE(file_contains(workflow, "make MODE="));
    REQUIRE(file_contains(workflow, "flags: " + cmd::sanitizer_flags(proj.config, "Asan") + "\n"));
    REQUIRE(file_contains(workflow, "flags: " + cmd::sanitizer_flags(proj.config, "Tsan") + "\n"));
}

TEST_CASE("run_new survives a failing git init", "[cmd][new]") {
    const TempDir dir;
    g_stub_newest_std = 23;
    const ScopedOverride newest_override(scaffold::newest_compilers_func(),
                                         scaffold::NewestCompilersFunc{&stub_newest_compilers});
    const ScopedOverride tags_override(scaffold::docker_hub_tags_func(),
                                       scaffold::DockerHubTagsFunc{&stub_no_network});
    const StubRunCommand git_fails("git");

    const ScopedCwd cwd(dir.path());
    const ScopedStdin not_a_terminal("");
    std::istringstream in("1\n1\n1\ndebian\n\n");
    const ui::ScopedInput scoped(in);

    auto result = cmd::run_new(std::vector<std::string>{"demo"});
    REQUIRE(result.has_value());
    REQUIRE(std::filesystem::exists(dir.path() / "demo" / "cup.toml"));
    REQUIRE_FALSE(std::filesystem::exists(dir.path() / "demo" / ".git"));
}

TEST_CASE("run_new fails fast on a colliding directory, before any prompt", "[cmd][new]") {
    const TempDir dir;
    REQUIRE(std::filesystem::create_directory(dir.path() / "demo"));

    const ScopedOverride select_guard(
        ui::select_interactive_func(),
        ui::SelectInteractiveFunc{
            [](std::string_view, std::span<const std::string>,
              std::size_t) -> std::expected<std::string, error::Error> {
                FAIL("select_interactive_func should not have been called");
                return std::unexpected(error::abort_error());
            }});
    const ScopedOverride text_guard(
        ui::text_interactive_func(),
        ui::TextInteractiveFunc{
            [](std::string_view, std::string_view,
              const ui::Validator&) -> std::expected<std::string, error::Error> {
                FAIL("text_interactive_func should not have been called");
                return std::unexpected(error::abort_error());
            }});

    const ScopedCwd cwd(dir.path());
    const ScopedStdin not_a_terminal("");

    const auto result = cmd::run_new(std::vector<std::string>{"demo"});
    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error().message() == "demo already exists");
}

// --- add.go / add_headers.go -------------------------------------------------

TEST_CASE("primary_preamble carries the GCC 14 workaround exactly when there is no std module",
          "[cmd][add]") {
    REQUIRE(cmd::primary_preamble(Config{.cpp_standard = 23, .std_module = false}) ==
            "module;\n#include <string>\n");
    REQUIRE(cmd::primary_preamble(Config{.cpp_standard = 23, .std_module = true}).empty());
}

TEST_CASE("pick_or_new", "[cmd][add]") {
    SECTION("no options prompts straight for a new name") {
        const ScopedStdin not_a_terminal("");
        std::istringstream in("alpha\n");
        const ui::ScopedInput scoped(in);
        auto r = cmd::pick_or_new("lib name?", {}, "new lib name?", scaffold::validate_ident);
        REQUIRE(r.has_value());
        REQUIRE(*r == "alpha");
    }
    SECTION("selecting an existing option returns it") {
        const ScopedStdin not_a_terminal("");
        std::istringstream in("1\n");
        const ui::ScopedInput scoped(in);
        const std::vector<std::string> options{"alpha", "beta"};
        auto r = cmd::pick_or_new("lib name?", options, "new lib name?", scaffold::validate_ident);
        REQUIRE(r.has_value());
        REQUIRE(*r == "alpha");
    }
    SECTION("selecting the sentinel (always last) falls through to a new name") {
        const ScopedStdin not_a_terminal("");
        std::istringstream in("3\ngamma\n");
        const ui::ScopedInput scoped(in);
        const std::vector<std::string> options{"alpha", "beta"};
        auto r = cmd::pick_or_new("lib name?", options, "new lib name?", scaffold::validate_ident);
        REQUIRE(r.has_value());
        REQUIRE(*r == "gamma");
    }
    SECTION("EOF on the picker aborts instead of falling through") {
        const ScopedStdin not_a_terminal("");
        std::istringstream in("");
        const ui::ScopedInput scoped(in);
        const std::vector<std::string> options{"alpha", "beta"};
        auto r = cmd::pick_or_new("lib name?", options, "new lib name?", scaffold::validate_ident);
        REQUIRE_FALSE(r.has_value());
        REQUIRE(error::is_abort(r.error()));
    }
}

TEST_CASE("choose_test_module prompts nothing when the project has no libs", "[cmd][add]") {
    const TempDir dir;
    const Project proj = scaffold_project(dir, "1", 23, "1");
    auto r = cmd::choose_test_module(proj);
    REQUIRE(r.has_value());
    REQUIRE(r->empty());
}

TEST_CASE("test_module_import", "[cmd][add]") {
    const TempDir dir;
    const Project modules_proj = scaffold_project(dir, "1", 23, "1");
    REQUIRE(cmd::test_module_import(modules_proj, "").empty());
    REQUIRE(cmd::test_module_import(modules_proj, "utils") == "import utils;\n");

    const TempDir headers_dir;
    const Project headers_proj = scaffold_project(headers_dir, "1", 17, "3");
    REQUIRE(cmd::test_module_import(headers_proj, "utils") == "#include \"utils.hpp\"\n");
}

TEST_CASE("add_app (cmake) writes a source, a CMakeLists, and registers the subdirectory",
          "[cmd][add][end-to-end]") {
    const TempDir dir;
    const Project proj = scaffold_project(dir, "1", 23, "1");

    const ScopedStdin not_a_terminal("");
    std::istringstream in("hello\n\n");
    const ui::ScopedInput scoped(in);

    auto result = cmd::add_app(proj);
    REQUIRE(result.has_value());

    const auto app_dir = proj.src() / "apps" / "hello";
    REQUIRE(std::filesystem::exists(app_dir / "hello.cpp"));
    REQUIRE(std::filesystem::exists(app_dir / "CMakeLists.txt"));
    REQUIRE(file_contains(proj.src() / "apps" / "CMakeLists.txt", "add_subdirectory(hello)"));
}

TEST_CASE("add_app (make) writes only the source, no CMakeLists anywhere", "[cmd][add][end-to-end][make]") {
    const TempDir dir;
    const Project proj = scaffold_project(dir, "2", 17, "1");

    const ScopedStdin not_a_terminal("");
    std::istringstream in("hello\n\n");
    const ui::ScopedInput scoped(in);

    auto result = cmd::add_app(proj);
    REQUIRE(result.has_value());

    const auto app_dir = proj.src() / "apps" / "hello";
    REQUIRE(std::filesystem::exists(app_dir / "hello.cpp"));
    REQUIRE_FALSE(std::filesystem::exists(app_dir / "CMakeLists.txt"));
}

TEST_CASE("add_lib (modules) creates a partitioned lib and registers it", "[cmd][add][end-to-end]") {
    const TempDir dir;
    const Project proj = scaffold_project(dir, "1", 23, "1");
    const std::size_t class_index = index_of_kind(proj.root, "modules", "class");

    const ScopedStdin not_a_terminal("");
    std::istringstream in("utils\n" + std::to_string(class_index) + "\n\n");
    const ui::ScopedInput scoped(in);

    auto result = cmd::add_lib(proj);
    REQUIRE(result.has_value());

    const auto lib_dir = proj.src() / "libs" / "utils";
    // utils-Utils.cppm, not Utils.cppm: that and utils.cppm are one file on a
    // case-insensitive filesystem (see Add.cpp's component_stem).
    REQUIRE(std::filesystem::exists(lib_dir / "utils-Utils.cppm"));
    REQUIRE(std::filesystem::exists(lib_dir / "utils.cppm"));
    REQUIRE(std::filesystem::exists(lib_dir / "CMakeLists.txt"));
    REQUIRE(file_contains(lib_dir / "CMakeLists.txt", "utils-Utils.cppm"));
    REQUIRE(file_contains(lib_dir / "utils.cppm", "export import :utils;"));
    REQUIRE(file_contains(proj.src() / "libs" / "CMakeLists.txt", "add_subdirectory(utils)"));
}

TEST_CASE("create_header_lib_at (headers family) creates a lib with a primary aggregator",
          "[cmd][add][end-to-end][headers]") {
    const TempDir dir;
    const Project proj = scaffold_project(dir, "1", 17, "1");
    const std::size_t class_index = index_of_kind(proj.root, "headers", "class");

    const ScopedStdin not_a_terminal("");
    std::istringstream in(std::to_string(class_index) + "\nUtils\n");
    const ui::ScopedInput scoped(in);

    const auto lib_dir = proj.src() / "libs" / "utils";
    auto result = cmd::create_header_lib_at(proj, "utils", lib_dir, proj.src() / "libs" / "CMakeLists.txt");
    REQUIRE(result.has_value());

    REQUIRE(std::filesystem::exists(lib_dir / "utils.hpp"));
    REQUIRE(file_contains(lib_dir / "utils.hpp", "#pragma once"));
    REQUIRE(std::filesystem::exists(lib_dir / "CMakeLists.txt"));
    REQUIRE(file_contains(proj.src() / "libs" / "CMakeLists.txt", "add_subdirectory(utils)"));
}

TEST_CASE("create_header_lib_at keeps a header-only component apart from the aggregator",
          "[cmd][add]") {
    // templated-class is header-only: its component is a .hpp, like the
    // utils.hpp aggregator, so Utils.hpp would be the same file on Windows.
    const TempDir dir;
    const Project proj = scaffold_project(dir, "1", 17, "1");
    const std::size_t kind_index = index_of_kind(proj.root, "headers", "templated-class");

    const ScopedStdin not_a_terminal("");
    std::istringstream in(std::to_string(kind_index) + "\nUtils\n");
    const ui::ScopedInput scoped(in);

    const auto lib_dir = proj.src() / "libs" / "utils";
    REQUIRE(cmd::create_header_lib_at(proj, "utils", lib_dir, proj.src() / "libs" / "CMakeLists.txt")
                .has_value());

    REQUIRE(std::filesystem::exists(lib_dir / "utils-Utils.hpp"));
    REQUIRE(file_contains(lib_dir / "utils.hpp", "#include \"utils-Utils.hpp\""));
    REQUIRE(file_contains(lib_dir / "CMakeLists.txt", "utils-Utils.hpp"));
}

TEST_CASE("add_file_to_lib never overwrites the primary interface with a same-named file",
          "[cmd][add]") {
    const TempDir dir;
    const Project proj = scaffold_project(dir, "1", 23, "1");
    const std::size_t class_index = index_of_kind(proj.root, "modules", "class");
    const auto lib_dir = proj.src() / "libs" / "utils";
    {
        const ScopedStdin not_a_terminal("");
        std::istringstream setup_in(std::to_string(class_index) + "\nCore\n");
        const ui::ScopedInput setup_scoped(setup_in);
        REQUIRE(cmd::create_lib_at(proj, "utils", lib_dir, proj.src() / "libs" / "CMakeLists.txt")
                    .has_value());
    }

    // A file named after the lib itself: utils.cppm is the primary interface.
    const ScopedStdin not_a_terminal("");
    std::istringstream in("utils\n" + std::to_string(class_index) + "\nHelper\n");
    const ui::ScopedInput scoped(in);
    REQUIRE(cmd::add_file_to_lib(proj, lib_dir).has_value());

    REQUIRE(std::filesystem::exists(lib_dir / "utils-utils.cppm"));
    REQUIRE(file_contains(lib_dir / "utils.cppm", "export module utils;"));
    REQUIRE(file_contains(lib_dir / "utils.cppm", "export import :core;"));
    REQUIRE(file_contains(lib_dir / "utils.cppm", "export import :utils;"));
    REQUIRE(file_contains(lib_dir / "CMakeLists.txt", "utils-utils.cppm"));
}

TEST_CASE("add_test (cmake) wires the test into src/tests/CMakeLists.txt and the root",
          "[cmd][add][end-to-end]") {
    const TempDir dir;
    const Project proj = scaffold_project(dir, "1", 23, "1");
    std::filesystem::create_directories(proj.src() / "tests");

    const ScopedStdin not_a_terminal("");
    std::istringstream in("smoke\n");
    const ui::ScopedInput scoped(in);

    auto result = cmd::add_test(proj);
    REQUIRE(result.has_value());

    REQUIRE(std::filesystem::exists(proj.src() / "tests" / "smoke.cpp"));
    REQUIRE(file_contains(proj.src() / "tests" / "CMakeLists.txt", "add_executable(smoke smoke.cpp)"));
    REQUIRE(file_contains(proj.src() / "tests" / "CMakeLists.txt", "add_test(NAME smoke COMMAND smoke)"));
    REQUIRE(file_contains(proj.root / "CMakeLists.txt", "add_subdirectory(src/tests)"));
}

// These exercise the "!x.has_value()) return unexpected(...)" propagation
// lines that follow every scaffold::write_file call: write_file itself only
// fails when its target already exists and the overwrite prompt is refused,
// so pre-creating the exact target and then starving stdin (EOF -> abort,
// same as a Ctrl-D) reaches that branch for real, without touching
// production code to add a test-only seam.

TEST_CASE("add_app reports a write failure when its CMakeLists exists and the overwrite "
          "prompt hits EOF",
          "[cmd][add]") {
    const TempDir dir;
    const Project proj = scaffold_project(dir, "1", 23, "1");
    const auto app_dir = proj.src() / "apps" / "hello";
    std::filesystem::create_directories(app_dir);
    std::ofstream(app_dir / "CMakeLists.txt") << "# stale\n";

    const ScopedStdin not_a_terminal("");
    std::istringstream in("hello\n\n");
    const ui::ScopedInput scoped(in);

    auto result = cmd::add_app(proj);
    REQUIRE_FALSE(result.has_value());
    REQUIRE(error::is_abort(result.error()));
    REQUIRE(std::filesystem::exists(app_dir / "hello.cpp"));
}

TEST_CASE("create_lib_at reports a write failure when the primary aggregator exists and the "
          "overwrite prompt hits EOF",
          "[cmd][add]") {
    const TempDir dir;
    const Project proj = scaffold_project(dir, "1", 23, "1");
    const std::size_t class_index = index_of_kind(proj.root, "modules", "class");
    const auto lib_dir = proj.src() / "libs" / "utils";
    std::filesystem::create_directories(lib_dir);
    std::ofstream(lib_dir / "utils.cppm") << "// stale primary\n";

    const ScopedStdin not_a_terminal("");
    std::istringstream in(std::to_string(class_index) + "\nUtils\n");
    const ui::ScopedInput scoped(in);

    auto result = cmd::create_lib_at(proj, "utils", lib_dir, proj.src() / "libs" / "CMakeLists.txt");
    REQUIRE_FALSE(result.has_value());
    REQUIRE(error::is_abort(result.error()));
    // The partition itself was written before the aggregator write failed.
    REQUIRE(std::filesystem::exists(lib_dir / "utils-Utils.cppm"));
}

TEST_CASE("create_lib_at reports a write failure when the CMakeLists exists and the "
          "overwrite prompt hits EOF",
          "[cmd][add]") {
    const TempDir dir;
    const Project proj = scaffold_project(dir, "1", 23, "1");
    const std::size_t class_index = index_of_kind(proj.root, "modules", "class");
    const auto lib_dir = proj.src() / "libs" / "utils";
    std::filesystem::create_directories(lib_dir);
    std::ofstream(lib_dir / "CMakeLists.txt") << "# stale\n";

    const ScopedStdin not_a_terminal("");
    std::istringstream in(std::to_string(class_index) + "\nUtils\n");
    const ui::ScopedInput scoped(in);

    auto result = cmd::create_lib_at(proj, "utils", lib_dir, proj.src() / "libs" / "CMakeLists.txt");
    REQUIRE_FALSE(result.has_value());
    REQUIRE(error::is_abort(result.error()));
    REQUIRE(std::filesystem::exists(lib_dir / "utils.cppm"));
}

TEST_CASE("add_file_to_lib reports a write failure when its component exists and the "
          "overwrite prompt hits EOF",
          "[cmd][add]") {
    const TempDir dir;
    const Project proj = scaffold_project(dir, "1", 23, "1");
    const std::size_t class_index = index_of_kind(proj.root, "modules", "class");
    const auto lib_dir = proj.src() / "libs" / "utils";
    {
        const ScopedStdin not_a_terminal("");
        std::istringstream setup_in(std::to_string(class_index) + "\nUtils\n");
        const ui::ScopedInput setup_scoped(setup_in);
        REQUIRE(cmd::create_lib_at(proj, "utils", lib_dir, proj.src() / "libs" / "CMakeLists.txt")
                    .has_value());
    }
    std::ofstream(lib_dir / "extra.cppm") << "// stale\n";

    const ScopedStdin not_a_terminal("");
    std::istringstream in("extra\n" + std::to_string(class_index) + "\nExtra\n");
    const ui::ScopedInput scoped(in);

    auto result = cmd::add_file_to_lib(proj, lib_dir);
    REQUIRE_FALSE(result.has_value());
    REQUIRE(error::is_abort(result.error()));
}

TEST_CASE("create_header_lib_at reports a write failure when the CMakeLists exists and the "
          "overwrite prompt hits EOF",
          "[cmd][add][headers]") {
    const TempDir dir;
    const Project proj = scaffold_project(dir, "1", 17, "1");
    const std::size_t class_index = index_of_kind(proj.root, "headers", "class");
    const auto lib_dir = proj.src() / "libs" / "utils";
    std::filesystem::create_directories(lib_dir);
    std::ofstream(lib_dir / "CMakeLists.txt") << "# stale\n";

    const ScopedStdin not_a_terminal("");
    std::istringstream in(std::to_string(class_index) + "\nUtils\n");
    const ui::ScopedInput scoped(in);

    auto result =
        cmd::create_header_lib_at(proj, "utils", lib_dir, proj.src() / "libs" / "CMakeLists.txt");
    REQUIRE_FALSE(result.has_value());
    REQUIRE(error::is_abort(result.error()));
}

TEST_CASE("add_file_to_header_lib reports a write failure when its header exists and the "
          "overwrite prompt hits EOF",
          "[cmd][add][headers]") {
    const TempDir dir;
    const Project proj = scaffold_project(dir, "1", 17, "1");
    const std::size_t class_index = index_of_kind(proj.root, "headers", "class");
    const auto lib_dir = proj.src() / "libs" / "utils";
    {
        const ScopedStdin not_a_terminal("");
        std::istringstream setup_in(std::to_string(class_index) + "\nUtils\n");
        const ui::ScopedInput setup_scoped(setup_in);
        REQUIRE(
            cmd::create_header_lib_at(proj, "utils", lib_dir, proj.src() / "libs" / "CMakeLists.txt")
                .has_value());
    }
    std::ofstream(lib_dir / "extra.h") << "// stale\n";

    const ScopedStdin not_a_terminal("");
    std::istringstream in("extra\n" + std::to_string(class_index) + "\nExtra\n");
    const ui::ScopedInput scoped(in);

    auto result = cmd::add_file_to_header_lib(proj, lib_dir);
    REQUIRE_FALSE(result.has_value());
    REQUIRE(error::is_abort(result.error()));
}

TEST_CASE("add_test reports a write failure when its source exists and the overwrite prompt "
          "hits EOF",
          "[cmd][add]") {
    const TempDir dir;
    const Project proj = scaffold_project(dir, "1", 23, "1");
    std::filesystem::create_directories(proj.src() / "tests");
    std::ofstream(proj.src() / "tests" / "smoke.cpp") << "// stale\n";

    const ScopedStdin not_a_terminal("");
    std::istringstream in("smoke\n");
    const ui::ScopedInput scoped(in);

    auto result = cmd::add_test(proj);
    REQUIRE_FALSE(result.has_value());
    REQUIRE(error::is_abort(result.error()));
}

TEST_CASE("run_new refuses to overwrite a directory that already exists", "[cmd][new]") {
    const TempDir dir;
    std::filesystem::create_directories(dir.path() / "demo");

    g_stub_newest_std = 23;
    const ScopedOverride newest_override(scaffold::newest_compilers_func(),
                                         scaffold::NewestCompilersFunc{&stub_newest_compilers});
    const ScopedOverride tags_override(scaffold::docker_hub_tags_func(),
                                       scaffold::DockerHubTagsFunc{&stub_no_network});
    const ScopedCwd cwd(dir.path());
    const ScopedStdin not_a_terminal("");
    std::istringstream in("demo\n1\n1\n1\ndebian\n\n");
    const ui::ScopedInput scoped(in);

    auto result = cmd::run_new({});
    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error().message() == "demo already exists");
}

TEST_CASE("scaffold_project_tree reports a write failure when CMakeLists.txt exists and the "
          "overwrite prompt hits EOF",
          "[cmd][new]") {
    const TempDir dir;
    const Project proj{dir.path(),
                       Config{.name = "demo",
                              .cpp_standard = 23,
                              .build_tool = "cmake",
                              .compiler = project::make_compiler_config(15, 18)}};
    std::filesystem::create_directories(proj.root);
    std::ofstream(proj.root / "CMakeLists.txt") << "# stale\n";

    const ScopedStdin not_a_terminal("");
    std::istringstream in("");
    const ui::ScopedInput scoped(in);

    auto result = cmd::scaffold_project_tree(proj, 23, 15, 18);
    REQUIRE_FALSE(result.has_value());
    REQUIRE(error::is_abort(result.error()));
}

TEST_CASE("scaffold_project_tree merges into an existing .gitignore instead of prompting",
          "[cmd][new]") {
    const TempDir dir;
    const Project proj{dir.path(),
                       Config{.name = "demo",
                              .cpp_standard = 23,
                              .build_tool = "cmake",
                              .compiler = project::make_compiler_config(15, 18)}};
    std::filesystem::create_directories(proj.root);
    std::ofstream(proj.root / ".gitignore") << "# stale\n";

    const ScopedStdin not_a_terminal("");
    std::istringstream in("");
    const ui::ScopedInput scoped(in);

    // No prompt is answered (the input is empty): merging never asks.
    auto result = cmd::scaffold_project_tree(proj, 23, 15, 18);
    REQUIRE(result.has_value());
    REQUIRE(std::filesystem::exists(proj.root / "CMakeLists.txt"));
    std::ifstream gi(proj.root / ".gitignore");
    const std::string merged{std::istreambuf_iterator<char>(gi), std::istreambuf_iterator<char>()};
    REQUIRE(merged.starts_with("# stale\n"));
    REQUIRE(merged.find("/build/\n") != std::string::npos);
}

TEST_CASE("scaffolding reports a sanitizers workflow it cannot write", "[cmd][new]") {
    for (const std::string tool : {"cmake", "make"}) {
        const TempDir dir;
        const Project proj{dir.path(),
                           Config{.name = "demo", .cpp_standard = 17, .build_tool = tool}};
        // A file where the workflow's directory has to go.
        std::ofstream(proj.root / ".github") << "in the way\n";

        const auto result = cmd::scaffold_project_tree(proj, 17, 0, 0);
        REQUIRE_FALSE(result.has_value());
        REQUIRE(result.error().message().find(".github") != std::string::npos);
    }
}

TEST_CASE("scaffolding reports a broken project-local sanitizers template", "[cmd][new]") {
    const TempDir dir;
    const Project proj{dir.path(),
                       Config{.name = "demo", .cpp_standard = 17, .build_tool = "make"}};
    const auto overrides = proj.root / ".cup" / "templates" / "project";
    std::filesystem::create_directories(overrides);
    std::ofstream(overrides / "sanitizers.yml.tmpl") << "name: {{unknown}}\n";

    const auto result = cmd::scaffold_project_tree(proj, 17, 0, 0);
    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error().message().find("{{unknown}}") != std::string::npos);
    REQUIRE_FALSE(std::filesystem::exists(proj.root / ".github"));
}

TEST_CASE("sanitizer_flags is empty for a mode without a sanitizer", "[cmd][new]") {
    REQUIRE(cmd::sanitizer_flags(Config{.name = "demo", .cpp_standard = 17}, "Debug").empty());
}

TEST_CASE("scaffold_make_tree reports a write failure when the Makefile exists and the "
          "overwrite prompt hits EOF",
          "[cmd][new]") {
    const TempDir dir;
    const Project proj{
        dir.path(), Config{.name = "demo", .cpp_standard = 17, .build_tool = "make"}};
    std::filesystem::create_directories(proj.root);
    std::ofstream(proj.root / "Makefile") << "# stale\n";

    const ScopedStdin not_a_terminal("");
    std::istringstream in("");
    const ui::ScopedInput scoped(in);

    auto result = cmd::scaffold_make_tree(proj, 17);
    REQUIRE_FALSE(result.has_value());
    REQUIRE(error::is_abort(result.error()));
}

TEST_CASE("scaffold_make_tree merges into an existing .gitignore instead of prompting",
          "[cmd][new]") {
    const TempDir dir;
    const Project proj{
        dir.path(), Config{.name = "demo", .cpp_standard = 17, .build_tool = "make"}};
    std::filesystem::create_directories(proj.root);
    std::ofstream(proj.root / ".gitignore") << "# stale\n";

    const ScopedStdin not_a_terminal("");
    std::istringstream in("");
    const ui::ScopedInput scoped(in);

    auto result = cmd::scaffold_make_tree(proj, 17);
    REQUIRE(result.has_value());
    REQUIRE(std::filesystem::exists(proj.root / "Makefile"));
    REQUIRE(file_contains(proj.root / ".gitignore", "# stale\n"));
    REQUIRE(file_contains(proj.root / ".gitignore", "*.o\n"));
}

TEST_CASE("run_new (c++23, std_module = false) never writes import std;", "[cmd][add][end-to-end]") {
    const TempDir dir;
    Project proj = scaffold_project(dir, "1", 23, "1");

    // No picker sets std_module yet (matches the Go source), so flip it by
    // hand and re-persist, the way cup's own cup.toml itself does.
    proj.config.std_module = false;
    REQUIRE(project::write_config(proj.root, proj.config).has_value());

    {
        const ScopedStdin not_a_terminal("");
        std::istringstream in("hello\n\n");
        const ui::ScopedInput scoped(in);
        REQUIRE(cmd::add_app(proj).has_value());
    }
    {
        const std::size_t class_index = index_of_kind(proj.root, "modules", "class");
        const ScopedStdin not_a_terminal("");
        std::istringstream in("utils\n" + std::to_string(class_index) + "\n\n");
        const ui::ScopedInput scoped(in);
        REQUIRE(cmd::add_lib(proj).has_value());
    }

    for (const auto& file : {proj.src() / "apps" / "hello" / "hello.cpp", proj.src() / "libs" / "utils" / "utils-Utils.cppm",
                             proj.src() / "libs" / "utils" / "utils.cppm"}) {
        REQUIRE_FALSE(file_contains(file, "import std;"));
    }
    REQUIRE(file_contains(proj.src() / "libs" / "utils" / "utils.cppm", "module;\n#include <string>\n"));
    REQUIRE(file_contains(proj.src() / "libs" / "utils" / "utils-Utils.cppm", "#include <print>"));
}

TEST_CASE("run_add dispatches an explicit category without prompting",
          "[cmd][add][end-to-end]") {
    const TempDir dir;
    const Project proj = scaffold_project(dir, "1", 23, "1");
    const ScopedCwd cwd(proj.root);

    const ScopedStdin not_a_terminal("");
    std::istringstream in("hello\n\n");
    const ui::ScopedInput scoped(in);

    auto result = cmd::run_add(std::vector<std::string>{"app"});
    REQUIRE(result.has_value());
    REQUIRE(std::filesystem::exists(proj.src() / "apps" / "hello" / "hello.cpp"));
}

TEST_CASE("run_add routes the third-party category to cup register, and rejects an "
          "unknown category",
          "[cmd][add]") {
    const TempDir dir;
    const Project proj = scaffold_project(dir, "1", 23, "1");
    const ScopedCwd cwd(proj.root);

    // method=apt-install(3), find_package name, apt package default, decline
    // the install prompt — exercises run_add's own dispatch responsibility
    // (routing to run_register), not register_apt's internals, which
    // thirdparty_cmd_test.cpp already covers directly.
    const ScopedStdin not_a_terminal("");
    std::istringstream in("3\nBoost\n\nn\n");
    const ui::ScopedInput scoped(in);
    auto third_party = cmd::run_add(std::vector<std::string>{"third-party"});
    REQUIRE(third_party.has_value());
    REQUIRE(file_contains(proj.root / "third_party" / "CMakeLists.txt", "find_package(Boost REQUIRED)"));

    auto unknown = cmd::run_add(std::vector<std::string>{"bogus"});
    REQUIRE_FALSE(unknown.has_value());
}

TEST_CASE("run_add prompts for a category, then offers to add another",
          "[cmd][add][end-to-end]") {
    const TempDir dir;
    const Project proj = scaffold_project(dir, "1", 23, "1");
    const ScopedCwd cwd(proj.root);

    const ScopedStdin not_a_terminal("");
    // category=app(1), app name, source filename (blank -> default), then
    // "add another?" answered no.
    std::istringstream in("1\nhello\n\nn\n");
    const ui::ScopedInput scoped(in);

    auto result = cmd::run_add({});
    REQUIRE(result.has_value());
    REQUIRE(std::filesystem::exists(proj.src() / "apps" / "hello" / "hello.cpp"));
}

TEST_CASE("add_file_to_lib adds a second component to an existing modules lib",
          "[cmd][add][end-to-end]") {
    const TempDir dir;
    const Project proj = scaffold_project(dir, "1", 23, "1");
    const std::size_t class_index = index_of_kind(proj.root, "modules", "class");

    {
        const ScopedStdin not_a_terminal("");
        std::istringstream in("utils\n" + std::to_string(class_index) + "\n\n");
        const ui::ScopedInput scoped(in);
        REQUIRE(cmd::add_lib(proj).has_value());
    }

    const auto lib_dir = proj.src() / "libs" / "utils";
    {
        const ScopedStdin not_a_terminal("");
        std::istringstream in("json\n" + std::to_string(class_index) + "\n\n");
        const ui::ScopedInput scoped(in);
        REQUIRE(cmd::add_file_to_lib(proj, lib_dir).has_value());
    }

    REQUIRE(std::filesystem::exists(lib_dir / "json.cppm"));
    REQUIRE(file_contains(lib_dir / "utils.cppm", "export import :json;"));
    REQUIRE(file_contains(lib_dir / "CMakeLists.txt", "json.cppm"));
}

TEST_CASE("extend_lib: file adds a component, subfolder recurses into a nested lib",
          "[cmd][add][end-to-end]") {
    const TempDir dir;
    const Project proj = scaffold_project(dir, "1", 23, "1");
    const std::size_t class_index = index_of_kind(proj.root, "modules", "class");

    {
        const ScopedStdin not_a_terminal("");
        std::istringstream in("utils\n" + std::to_string(class_index) + "\n\n");
        const ui::ScopedInput scoped(in);
        REQUIRE(cmd::add_lib(proj).has_value());
    }
    const auto lib_dir = proj.src() / "libs" / "utils";

    SECTION("file") {
        const ScopedStdin not_a_terminal("");
        std::istringstream in("1\njson\n" + std::to_string(class_index) + "\n\n");
        const ui::ScopedInput scoped(in);
        REQUIRE(cmd::extend_lib(proj, lib_dir).has_value());
        REQUIRE(std::filesystem::exists(lib_dir / "json.cppm"));
    }

    SECTION("subfolder") {
        const ScopedStdin not_a_terminal("");
        // extend-as=subfolder(2); no existing subfolders, so pick_or_new goes
        // straight to a text prompt for the name; then createLibAt's own kind
        // + symbol (blank -> default) prompts for the nested lib.
        std::istringstream in("2\nnested\n" + std::to_string(class_index) + "\n\n");
        const ui::ScopedInput scoped(in);
        REQUIRE(cmd::extend_lib(proj, lib_dir).has_value());
        REQUIRE(std::filesystem::exists(lib_dir / "nested" / "nested.cppm"));
        REQUIRE(file_contains(lib_dir / "CMakeLists.txt", "add_subdirectory(nested)"));
    }

    SECTION("an already-existing subfolder recurses into it instead of recreating it") {
        {
            const ScopedStdin not_a_terminal("");
            std::istringstream in("2\nnested\n" + std::to_string(class_index) + "\n\n");
            const ui::ScopedInput scoped(in);
            REQUIRE(cmd::extend_lib(proj, lib_dir).has_value());
        }

        const ScopedStdin not_a_terminal("");
        // extend-as=subfolder(2); "nested" already exists, so pick_or_new
        // offers it as option 1 instead of prompting for a new name; then
        // extend_lib recurses into it and adds a file there.
        std::istringstream in("2\n1\n1\ninner\n" + std::to_string(class_index) + "\n\n");
        const ui::ScopedInput scoped(in);
        REQUIRE(cmd::extend_lib(proj, lib_dir).has_value());
        REQUIRE(std::filesystem::exists(lib_dir / "nested" / "inner.cppm"));
    }
}

TEST_CASE("add_lib on a headers-family project delegates through create_lib_at",
          "[cmd][add][end-to-end][headers]") {
    const TempDir dir;
    // std_choice "3", not "1": cmake's standard list is [23,20,17,14,11], and
    // this test genuinely needs !proj.uses_modules() to exercise
    // create_lib_at's own header-family dispatch branch (unlike the other
    // headers-family tests here, which call create_header_lib_at directly
    // and so don't depend on the fixture project's actual standard).
    const Project proj = scaffold_project(dir, "1", 17, "3");
    const std::size_t class_index = index_of_kind(proj.root, "headers", "class");

    const ScopedStdin not_a_terminal("");
    std::istringstream in("utils\n" + std::to_string(class_index) + "\n\n");
    const ui::ScopedInput scoped(in);

    auto result = cmd::add_lib(proj);
    REQUIRE(result.has_value());
    REQUIRE(std::filesystem::exists(proj.src() / "libs" / "utils" / "utils.hpp"));
}

TEST_CASE("add_file_to_header_lib adds a second component to an existing header lib",
          "[cmd][add][end-to-end][headers]") {
    const TempDir dir;
    const Project proj = scaffold_project(dir, "1", 17, "1");
    const std::size_t class_index = index_of_kind(proj.root, "headers", "class");

    const auto lib_dir = proj.src() / "libs" / "utils";
    {
        const ScopedStdin not_a_terminal("");
        std::istringstream in(std::to_string(class_index) + "\nUtils\n");
        const ui::ScopedInput scoped(in);
        REQUIRE(cmd::create_header_lib_at(proj, "utils", lib_dir,
                                               proj.src() / "libs" / "CMakeLists.txt")
                    .has_value());
    }
    {
        const ScopedStdin not_a_terminal("");
        std::istringstream in("json\n" + std::to_string(class_index) + "\n\n");
        const ui::ScopedInput scoped(in);
        REQUIRE(cmd::add_file_to_header_lib(proj, lib_dir).has_value());
    }

    REQUIRE(std::filesystem::exists(lib_dir / "json.h"));
    REQUIRE(std::filesystem::exists(lib_dir / "json.cpp"));
    REQUIRE(file_contains(lib_dir / "utils.hpp", "#include \"json.h\""));
    REQUIRE(file_contains(lib_dir / "CMakeLists.txt", "json.h"));
}

TEST_CASE("create_header_lib_at under Make writes no CMakeLists and no parent registration",
          "[cmd][add][end-to-end][make]") {
    const TempDir dir;
    const Project proj = scaffold_project(dir, "2", 17, "1");
    const std::size_t class_index = index_of_kind(proj.root, "headers", "class");

    const ScopedStdin not_a_terminal("");
    std::istringstream in(std::to_string(class_index) + "\n\n");
    const ui::ScopedInput scoped(in);

    const auto lib_dir = proj.src() / "libs" / "utils";
    auto result = cmd::create_header_lib_at(proj, "utils", lib_dir,
                                                  proj.src() / "libs" / "CMakeLists.txt");
    REQUIRE(result.has_value());
    REQUIRE(std::filesystem::exists(lib_dir / "utils.hpp"));
    REQUIRE_FALSE(std::filesystem::exists(lib_dir / "CMakeLists.txt"));
}

TEST_CASE("choose_test_module prompts and returns the chosen lib, or \"\" for [none]",
          "[cmd][add]") {
    const TempDir dir;
    const Project proj = scaffold_project(dir, "1", 23, "1");
    std::filesystem::create_directories(proj.src() / "libs" / "utils");

    SECTION("choosing the lib") {
        const ScopedStdin not_a_terminal("");
        std::istringstream in("2\n");
        const ui::ScopedInput scoped(in);
        auto module = cmd::choose_test_module(proj);
        REQUIRE(module.has_value());
        REQUIRE(*module == "utils");
    }
    SECTION("choosing [none]") {
        const ScopedStdin not_a_terminal("");
        std::istringstream in("1\n");
        const ui::ScopedInput scoped(in);
        auto module = cmd::choose_test_module(proj);
        REQUIRE(module.has_value());
        REQUIRE(module->empty());
    }
}

// --- name patterns declared by templates ------------------------------------

namespace {

// Everything under root, so a test can prove a refused add created nothing.
std::vector<std::string> tree(const std::filesystem::path& root) {
    std::vector<std::string> paths;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root)) {
        paths.push_back(entry.path().string());
    }
    std::ranges::sort(paths);
    return paths;
}

void declare_pattern(const Project& proj, std::string_view kind, std::string_view pattern) {
    const auto dir = proj.path(tmpl::kProjectTemplateDir, kind);
    std::filesystem::create_directories(dir);
    std::ofstream out(dir / tmpl::kNamePatternFile, std::ios::binary);
    out << pattern << '\n';
    REQUIRE(out.good());
}

}

TEST_CASE("cup add refuses a piped name its template's pattern rejects, and creates nothing",
          "[cmd][add][name-pattern]") {
    const auto refuses = [](const Project& proj, const std::string& category,
                            const std::string& answers, std::string_view name) {
        INFO("category: " << category);
        const auto before = tree(proj.root);
        const ScopedCwd cwd(proj.root);
        const ScopedStdin not_a_terminal("");
        std::istringstream in(answers);
        const ui::ScopedInput scoped(in);

        const auto result = cmd::run_add(std::vector<std::string>{category});
        REQUIRE_FALSE(result.has_value());
        REQUIRE(result.error().message().contains(name));
        REQUIRE(result.error().message().contains("X[a-z]+"));
        REQUIRE(tree(proj.root) == before);
    };

    // C++23 (modules) and C++17 (headers), by position in the cmake standards.
    for (const auto& [std, choice] : {std::pair{23, "1"}, std::pair{17, "3"}}) {
        const TempDir dir;
        const Project proj = scaffold_project(dir, "1", std, choice);
        REQUIRE(proj.config.standard() == std);
        const std::string_view family = cmd::template_family(proj);
        const auto kind = std::to_string(index_of_kind(proj.root, family, "class"));
        {
            // A lib to extend, added before any pattern is declared.
            const ScopedStdin not_a_terminal("");
            std::istringstream in("base\n" + kind + "\n\n");
            const ui::ScopedInput scoped(in);
            REQUIRE(cmd::add_lib(proj).has_value());
        }
        for (const auto* k : {"app", "test", "class"}) {
            declare_pattern(proj, k, "X[a-z]+");
        }
        // The blank answers after a refused name must not be taken for a new one.
        refuses(proj, "app", "hello\n\n\n", "\"hello\"");
        refuses(proj, "test", "hello\n1\n", "\"hello\"");
        // The lib picker offers [base, [new…]].
        refuses(proj, "lib", "2\nutils\n" + kind + "\n\n\n", "\"Utils\"");
        // base, then "file".
        refuses(proj, "lib", "1\n1\nextra\n" + kind + "\nWidget\n", "\"Widget\"");
    }
}

TEST_CASE("cup add asks again on a terminal when the pattern rejects the name",
          "[cmd][add][name-pattern]") {
    const TempDir dir;
    const Project proj = scaffold_project(dir, "1", 23, "1");
    declare_pattern(proj, "app", "X[a-z]+");

    // A terminal without raw mode: ui::text then prompts line by line.
    const ScopedOverride tty(core::services().is_tty, std::function<bool(int)>([](int) { return true; }));
    const ScopedOverride raw(
        core::services().enter_raw_mode,
        std::function<std::expected<core::RawMode, error::Error>(int)>(
            [](int) { return std::unexpected(error::Error("stubbed: no raw mode")); }));
    std::istringstream in("not-an-identifier\nhello\nXhello\n\n");
    const ui::ScopedInput scoped(in);

    REQUIRE(cmd::add_app(proj).has_value());
    REQUIRE(std::filesystem::exists(proj.src() / "apps" / "Xhello" / "Xhello.cpp"));
    REQUIRE_FALSE(std::filesystem::exists(proj.src() / "apps" / "hello"));
}

TEST_CASE("cup add fails on an invalid pattern before asking for the name",
          "[cmd][add][name-pattern]") {
    const TempDir dir;
    const Project proj = scaffold_project(dir, "1", 23, "1");
    declare_pattern(proj, "app", "([a-z");
    const auto before = tree(proj.root);

    const ScopedStdin not_a_terminal("");
    std::istringstream in("hello\n\n");
    const ui::ScopedInput scoped(in);

    const auto result = cmd::add_app(proj);
    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error().message().contains("\"app\""));
    REQUIRE(result.error().message().contains("([a-z"));
    REQUIRE(tree(proj.root) == before);
}
