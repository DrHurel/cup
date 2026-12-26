#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "TempDir.hpp"

import cmd;
import project;

namespace {

using cup::test::TempDir;
using project::LinkConfig;
using project::Linkage;
using Args = std::vector<std::string>;

project::Project make_project(const TempDir& dir, LinkConfig link) {
    return project::Project{dir.path(),
                            project::Config{.name = "demo", .cpp_standard = 17, .link = link}};
}

}  // namespace

TEST_CASE("take_link_options applies the options and keeps the other arguments", "[cmd][link]") {
    LinkConfig link{.apps = Linkage::kStatic};

    const Args args{"--dependencies=static", "--libs", "static", "Release", "--apps=dynamic", "hello", "--", "--libs=x"};
    const auto rest = cmd::take_link_options(args, link);
    REQUIRE(rest.has_value());
    // What follows "--" is the program's, whatever it looks like.
    REQUIRE(*rest == Args{"Release", "hello", "--", "--libs=x"});
    REQUIRE((link.apps == Linkage::kDynamic));
    REQUIRE((link.libs == Linkage::kStatic));
    REQUIRE((link.dependencies == Linkage::kStatic));
}

TEST_CASE("take_link_options rejects a missing or unknown value", "[cmd][link]") {
    LinkConfig link;
    const auto missing = cmd::take_link_options(Args{"--apps"}, link);
    REQUIRE_FALSE(missing.has_value());
    REQUIRE(missing.error().message() == "--apps needs a value");

    const auto unknown = cmd::take_link_options(Args{"--libs=shared"}, link);
    REQUIRE_FALSE(unknown.has_value());
    REQUIRE(unknown.error().message() == "--libs \"shared\": want static or dynamic");
    REQUIRE(link.empty());
}

TEST_CASE("check_link only refuses static apps with something dynamic", "[cmd][link]") {
    REQUIRE(cmd::check_link({}).has_value());
    REQUIRE(cmd::check_link({.apps = Linkage::kStatic}).has_value());
    REQUIRE(cmd::check_link({.libs = Linkage::kDynamic}).has_value());
    REQUIRE(cmd::check_link({.libs = Linkage::kDynamic, .dependencies = Linkage::kStatic})
                .has_value());
    REQUIRE_FALSE(
        cmd::check_link({.apps = Linkage::kStatic, .libs = Linkage::kDynamic}).has_value());
    REQUIRE_FALSE(cmd::check_link({.apps = Linkage::kStatic, .dependencies = Linkage::kDynamic})
                      .has_value());
}

TEST_CASE("cmake_link_args writes the choice and undoes it once dropped", "[cmd][link][cmake]") {
    const TempDir dir;
    const auto build = dir.path() / "build" / "Debug";
    const auto file = build / "cup-link.cmake";

    // Nothing chosen, now or before: no file, no argument.
    REQUIRE(cmd::cmake_link_args(make_project(dir, {}), build).value() == Args{});
    REQUIRE_FALSE(std::filesystem::exists(file));

    const auto chosen =
        cmd::cmake_link_args(make_project(dir, {.libs = Linkage::kDynamic}), build);
    REQUIRE(chosen.has_value());
    REQUIRE(*chosen == Args{"-DCMAKE_PROJECT_INCLUDE:FILEPATH=" + file.generic_string()});
    REQUIRE(std::filesystem::exists(file));

    // An unchanged choice leaves the file alone, so CMake is not re-run for it.
    const auto old = std::filesystem::file_time_type::clock::now() - std::chrono::hours(1);
    std::filesystem::last_write_time(file, old);
    const auto stamped = std::filesystem::last_write_time(file);
    REQUIRE(cmd::cmake_link_args(make_project(dir, {.libs = Linkage::kDynamic}), build).has_value());
    REQUIRE((std::filesystem::last_write_time(file) == stamped));

    REQUIRE(cmd::cmake_link_args(make_project(dir, {}), build).value() ==
            Args{"-UCMAKE_PROJECT_INCLUDE"});
    REQUIRE_FALSE(std::filesystem::exists(file));
}

TEST_CASE("cmake_link_args forgets the found libraries when their kind changes",
          "[cmd][link][cmake]") {
    const TempDir dir;
    const auto build = dir.path() / "build" / "Debug";
    const std::string include =
        "-DCMAKE_PROJECT_INCLUDE:FILEPATH=" + (build / "cup-link.cmake").generic_string();
    const auto args_for = [&dir, &build](LinkConfig link) {
        return cmd::cmake_link_args(make_project(dir, link), build).value();
    };

    const Args forget{include, "-U*_LIBRARY", "-U*_LIBRARY_DEBUG", "-U*_LIBRARY_RELEASE"};
    REQUIRE(args_for({.dependencies = Linkage::kStatic}) == forget);
    REQUIRE(args_for({.dependencies = Linkage::kStatic}) == Args{include});
    // Static apps imply static dependencies: same kind, nothing to forget.
    REQUIRE(args_for({.apps = Linkage::kStatic}) == Args{include});
    REQUIRE(args_for({.dependencies = Linkage::kDynamic}) == forget);
    REQUIRE(args_for({.dependencies = Linkage::kStatic}) == forget);
    REQUIRE(args_for({}) == Args{"-UCMAKE_PROJECT_INCLUDE", "-U*_LIBRARY", "-U*_LIBRARY_DEBUG",
                                 "-U*_LIBRARY_RELEASE"});
}

TEST_CASE("cmake_link_args reports a conflict and a file it cannot write", "[cmd][link][cmake]") {
    const TempDir dir;
    REQUIRE_FALSE(cmd::cmake_link_args(make_project(dir, {.apps = Linkage::kStatic,
                                                          .libs = Linkage::kDynamic}),
                                       dir.path() / "build")
                      .has_value());

    dir.write("blocked", "a file, not a directory");
    REQUIRE_FALSE(cmd::cmake_link_args(make_project(dir, {.apps = Linkage::kStatic}),
                                       dir.path() / "blocked")
                      .has_value());
}

TEST_CASE("make_link_args needs a Makefile that reads the choice", "[cmd][link][make]") {
    const TempDir dir;
    REQUIRE(cmd::make_link_args(make_project(dir, {})).value() == Args{});
    // What any Makefile already does needs no support from it.
    REQUIRE(cmd::make_link_args(make_project(dir, {.libs = Linkage::kStatic})).value() ==
            Args{"CUP_LINK_LIBS=static"});
    REQUIRE_FALSE(cmd::make_link_args(make_project(dir, {.libs = Linkage::kDynamic})).has_value());

    REQUIRE_FALSE(
        cmd::make_link_args(make_project(dir, {.dependencies = Linkage::kStatic})).has_value());

    dir.write("Makefile", "CUP_LINK_DEPENDENCIES ?= dynamic\n");
    REQUIRE(cmd::make_link_args(
                make_project(dir, {.apps = Linkage::kDynamic, .libs = Linkage::kDynamic}))
                .value() == Args{"CUP_LINK_APPS=dynamic", "CUP_LINK_LIBS=dynamic"});
    REQUIRE_FALSE(cmd::make_link_args(
                      make_project(dir, {.apps = Linkage::kStatic, .libs = Linkage::kDynamic}))
                      .has_value());
}
