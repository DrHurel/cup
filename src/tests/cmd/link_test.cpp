#include <catch2/catch_test_macros.hpp>

#include "TestCompat.hpp"

#include <filesystem>
#include <fstream>
#include <ios>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "TempDir.hpp"

import cmd;
import project;
import ui;

namespace {

using cup::test::TempDir;
using project::Config;
using project::Project;
using Args = std::vector<std::string>;

// Puts the test in dir with stdin answering answers, one prompt per line, and
// never a terminal.
class Session {
public:
    Session(const std::filesystem::path& dir, const std::string& answers)
        : previous_(std::filesystem::current_path()), in_(answers), scoped_(in_) {
        std::filesystem::current_path(dir);
        int fds[2]{};
        REQUIRE(::pipe(fds) == 0);
        saved_ = ::dup(STDIN_FILENO);
        REQUIRE(::dup2(fds[0], STDIN_FILENO) == STDIN_FILENO);
        ::close(fds[0]);
        ::close(fds[1]);
    }
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    ~Session() {
        ::dup2(saved_, STDIN_FILENO);
        ::close(saved_);
        std::filesystem::current_path(previous_);
    }

private:
    std::filesystem::path previous_;
    std::istringstream in_;
    ui::ScopedInput scoped_;
    int saved_ = -1;
};

std::string slurp(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// An app (hello), a test (base_test), a compiled lib (base), a header-only one
// (tiny), a module lib in a subfolder (json) and two third-party
// dependencies.
Project make_project(const TempDir& dir, std::string_view tool = "cmake") {
    const Config cfg{.name = "demo", .cpp_standard = 20, .build_tool = std::string(tool)};
    REQUIRE(project::write_config(dir.path(), cfg).has_value());
    dir.write("src/apps/hello/CMakeLists.txt", "add_executable(hello hello.cpp)\n");
    dir.write("src/tests/CMakeLists.txt", "add_executable(base_test base_test.cpp)\n");
    dir.write("src/libs/base/CMakeLists.txt",
              "# add_library(ghost)\nadd_library(base STATIC)\nadd_library(demo::base ALIAS base)\n"
              "add_library(base_alias ALIAS base)\n");
    dir.write("src/libs/base/base.hpp", "");
    dir.write("src/libs/tiny/CMakeLists.txt", "add_library(tiny INTERFACE)\n");
    dir.write("src/libs/utils/json/CMakeLists.txt", "add_library(json)\n");
    dir.write("src/libs/utils/json/json.cppm", "");
    dir.write("third_party/CMakeLists.txt",
              "include(FetchContent)\nadd_subdirectory(fmt)\n"
              "find_package(GTest REQUIRED) # cup-apt: libgtest-dev\n");
    return Project{dir.path(), cfg};
}

}  // namespace

TEST_CASE("discover_targets lists the project's own targets", "[cmd][link]") {
    const TempDir dir;
    const auto targets = cmd::discover_targets(make_project(dir));
    std::vector<std::string> seen;
    for (const auto& t : targets) {
        seen.push_back(t.name + ":" + t.kind + (t.interface ? ":interface" : ""));
    }
    REQUIRE(seen == Args{"base:lib", "base_test:test", "hello:app", "json:lib",
                         "tiny:lib:interface"});
}

TEST_CASE("link_target writes a line scoped for the kind of target", "[cmd][link]") {
    const TempDir dir;
    const Project proj = make_project(dir);

    REQUIRE(cmd::link_target(proj, "hello", "json").has_value());
    REQUIRE(cmd::link_target(proj, "hello", "json").has_value());  // already wired: a no-op
    REQUIRE(slurp(dir.path() / "src/apps/hello/CMakeLists.txt") ==
            "add_executable(hello hello.cpp)\ntarget_link_libraries(hello PRIVATE json)\n");

    REQUIRE(cmd::link_target(proj, "json", "base").has_value());
    REQUIRE(slurp(dir.path() / "src/libs/utils/json/CMakeLists.txt") ==
            "add_library(json)\ntarget_link_libraries(json PUBLIC base)\n");

    REQUIRE(cmd::link_target(proj, "tiny", "base").has_value());
    REQUIRE(slurp(dir.path() / "src/libs/tiny/CMakeLists.txt") ==
            "add_library(tiny INTERFACE)\ntarget_link_libraries(tiny INTERFACE base)\n");
}

TEST_CASE("link_target follows a hand-written call", "[cmd][link]") {
    const TempDir dir;
    const Project proj = make_project(dir);
    const auto cmake = dir.path() / "src/apps/hello/CMakeLists.txt";

    SECTION("without a scope, CMake wants the next call without one too") {
        dir.write("src/apps/hello/CMakeLists.txt",
                  "add_executable(hello hello.cpp)\ntarget_link_libraries(hello m)\n");
        REQUIRE(cmd::link_target(proj, "hello", "base").has_value());
        REQUIRE(slurp(cmake).ends_with("target_link_libraries(hello m)\n"
                                       "target_link_libraries(hello base)\n"));
    }
    SECTION("over several lines, its items count as linked but are not cup's to remove") {
        const std::string text = "add_executable(hello hello.cpp)\n"
                                 "target_link_libraries(hello\n  PRIVATE\n    base # core\n    json)\n";
        dir.write("src/apps/hello/CMakeLists.txt", text);
        REQUIRE(cmd::linked_items(cmd::discover_targets(proj)[2]) == Args{"base", "json"});
        REQUIRE(cmd::link_target(proj, "hello", "base").has_value());
        const auto removed = cmd::unlink_target(proj, "hello", "base");
        REQUIRE_FALSE(removed.has_value());
        REQUIRE(removed.error().message().contains("by hand"));
        REQUIRE(slurp(cmake) == text);
    }
}

TEST_CASE("link_target refuses what cannot build", "[cmd][link]") {
    const TempDir dir;
    const Project proj = make_project(dir);
    const auto message = [&proj](std::string_view target, std::string_view dep) {
        const auto linked = cmd::link_target(proj, target, dep);
        REQUIRE_FALSE(linked.has_value());
        return linked.error().message();
    };

    REQUIRE(message("nope", "base").contains("Known: base, base_test, hello, json, tiny"));
    REQUIRE(message("hello", "nope").contains("Known: base, json, tiny, fmt, GTest"));
    REQUIRE(message("base", "hello").contains("only a lib can be depended on"));
    REQUIRE(message("base", "base").contains("itself"));

    REQUIRE(cmd::link_target(proj, "json", "tiny").has_value());
    REQUIRE(cmd::link_target(proj, "tiny", "base").has_value());
    REQUIRE(message("base", "json").contains("cycle"));
}

TEST_CASE("link_target wires third-party dependencies", "[cmd][link]") {
    const TempDir dir;
    const Project proj = make_project(dir);
    const auto cmake = dir.path() / "src/apps/hello/CMakeLists.txt";

    REQUIRE(cmd::link_target(proj, "hello", "GTest").has_value());
    REQUIRE(cmd::link_target(proj, "hello", "GTest::gtest_main").has_value());
    REQUIRE(cmd::link_target(proj, "hello", "fmt").has_value());
    REQUIRE(slurp(cmake) == "add_executable(hello hello.cpp)\n"
                            "target_link_libraries(hello PRIVATE GTest::GTest)\n"
                            "target_link_libraries(hello PRIVATE GTest::gtest_main)\n"
                            "target_link_libraries(hello PRIVATE fmt)\n");
    // A file from before `cup link` starts sharing the packages it finds.
    REQUIRE(slurp(dir.path() / "third_party/CMakeLists.txt")
                .starts_with("set(CMAKE_FIND_PACKAGE_TARGETS_GLOBAL TRUE)\ninclude(FetchContent)\n"));

    SECTION("unlink takes the registered name") {
        REQUIRE(cmd::unlink_target(proj, "hello", "GTest").has_value());
        REQUIRE_FALSE(slurp(cmake).contains("GTest::GTest"));
        REQUIRE(slurp(cmake).contains("GTest::gtest_main"));
        REQUIRE_FALSE(cmd::unlink_target(proj, "hello", "GTest").has_value());
        REQUIRE_FALSE(cmd::unlink_target(proj, "nope", "GTest").has_value());
    }
    SECTION("unlink_third_party drops all of a dependency's targets, and only those") {
        REQUIRE(cmd::unlink_third_party(proj, "GTest").has_value());
        REQUIRE(slurp(cmake) == "add_executable(hello hello.cpp)\n"
                                "target_link_libraries(hello PRIVATE fmt)\n");
    }
}

TEST_CASE("run_link takes several dependencies, or prompts", "[cmd][link]") {
    const TempDir dir;
    make_project(dir);
    const auto cmake = dir.path() / "src/apps/hello/CMakeLists.txt";

    SECTION("arguments") {
        const Session session(dir.path(), "");
        REQUIRE(cmd::run_link(Args{"hello", "base", "json"}).has_value());
        REQUIRE(slurp(cmake).contains("PRIVATE base)\ntarget_link_libraries(hello PRIVATE json)"));
        REQUIRE_FALSE(cmd::run_link(Args{"hello", "nope"}).has_value());
        REQUIRE_FALSE(cmd::run_link(Args{"nope"}).has_value());
        REQUIRE(cmd::run_unlink(Args{"hello", "base", "json"}).has_value());
        REQUIRE(slurp(cmake) == "add_executable(hello hello.cpp)\n");
        REQUIRE(cmd::run_unlink(Args{"hello"}).has_value());  // nothing left: says so
    }
    SECTION("a lib picked from the lists") {
        const Session session(dir.path(), "3\n2\n");  // hello; base, json, tiny, fmt, GTest
        REQUIRE(cmd::run_link({}).has_value());
        REQUIRE(slurp(cmake).contains("target_link_libraries(hello PRIVATE json)"));
    }
    SECTION("a third-party dependency also asks for its CMake target") {
        const Session session(dir.path(), "5\nGTest::gtest\n1\n");
        REQUIRE(cmd::run_link(Args{"hello"}).has_value());
        REQUIRE(slurp(cmake).contains("target_link_libraries(hello PRIVATE GTest::gtest)"));
        REQUIRE(cmd::run_unlink(Args{"hello"}).has_value());
        REQUIRE_FALSE(slurp(cmake).contains("target_link_libraries"));
    }
    SECTION("no answer aborts") {
        const Session session(dir.path(), "");
        REQUIRE_FALSE(cmd::run_link({}).has_value());
        REQUIRE_FALSE(cmd::run_link(Args{"hello"}).has_value());
    }
}

TEST_CASE("run_link without anything to wire", "[cmd][link]") {
    const TempDir dir;
    SECTION("outside a project") {
        const Session session(dir.path(), "");
        REQUIRE_FALSE(cmd::run_link({}).has_value());
    }
    SECTION("a project without targets, then with a lone app") {
        const Config cfg{.name = "demo", .cpp_standard = 20};
        REQUIRE(project::write_config(dir.path(), cfg).has_value());
        const Session session(dir.path(), "");
        REQUIRE_FALSE(cmd::run_link({}).has_value());
        dir.write("src/apps/hello/CMakeLists.txt", "add_executable(hello hello.cpp)\n");
        REQUIRE_FALSE(cmd::run_link(Args{"hello"}).has_value());
    }
    SECTION("Make sees every lib already") {
        make_project(dir, "make");
        const Session session(dir.path(), "");
        REQUIRE(cmd::run_link(Args{"hello", "base"}).has_value());
        REQUIRE_FALSE(slurp(dir.path() / "src/apps/hello/CMakeLists.txt").contains("target_link"));
    }
}
