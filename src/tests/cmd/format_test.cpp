#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "TempDir.hpp"

import cmd;
import core;

namespace {

using cup::test::TempDir;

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
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// Stands in for clang-format at both process seams: a file is unformatted
// while it contains "BAD", and -i replaces it with "good\n". The real tool is
// exercised by functional/format.bats.
class FakeClangFormat {
public:
    FakeClangFormat()
        : capture_(core::capture_command_func()), run_(core::run_command_func()) {
        core::capture_command_func() =
            [this](const std::filesystem::path& dir, std::string_view name,
                   std::span<const std::string> args) { return capture(dir, name, args); };
        core::run_command_func() = [this](const std::filesystem::path& dir, std::string_view name,
                                          std::span<const std::string> args) {
            return rewrite(dir, name, args);
        };
    }
    ~FakeClangFormat() {
        core::capture_command_func() = std::move(capture_);
        core::run_command_func() = std::move(run_);
    }
    FakeClangFormat(const FakeClangFormat&) = delete;
    FakeClangFormat& operator=(const FakeClangFormat&) = delete;

    bool installed = true;
    bool style_valid = true;
    bool can_write = true;
    std::size_t longest_command = 0;
    std::vector<std::string> rewritten;

private:
    static std::span<const std::string> files_of(std::span<const std::string> args) {
        const auto dashes = std::ranges::find(args, "--");
        REQUIRE(dashes != args.end());
        return args.subspan(static_cast<std::size_t>(dashes - args.begin()) + 1);
    }

    std::expected<std::string, error::Error> capture(const std::filesystem::path& dir,
                                                     std::string_view name,
                                                     std::span<const std::string> args) {
        REQUIRE(name == "clang-format");
        if (!installed) {
            return std::unexpected(error::Error("No such file or directory"));
        }
        if (args.front() == "--version") {
            return "clang-format version 18.1.3";
        }
        if (!style_valid) {
            return std::unexpected(error::Error("exit status 1"));
        }
        std::string out;
        std::size_t chars = 0;
        for (const std::string& file : files_of(args)) {
            chars += file.size() + 1;
            out += "<replacements xml:space='preserve' incomplete_format='false'>\n";
            if (read(dir / file).contains("BAD")) {
                out += "<replacement offset='0' length='3'>good</replacement>\n";
            }
            out += "</replacements>\n";
        }
        longest_command = std::max(longest_command, chars);
        return out;
    }

    std::expected<void, error::Error> rewrite(const std::filesystem::path& dir,
                                              std::string_view name,
                                              std::span<const std::string> args) {
        REQUIRE(name == "clang-format");
        REQUIRE(std::ranges::contains(args, "-i"));
        if (!can_write) {
            return std::unexpected(error::Error("exit status 1"));
        }
        for (const std::string& file : files_of(args)) {
            std::ofstream(dir / file, std::ios::binary) << "good\n";
            rewritten.push_back(file);
        }
        return {};
    }

    core::CaptureCommandFunc capture_;
    core::RunCommandFunc run_;
};

void write_project(const TempDir& dir) {
    dir.write("cup.toml", "name = \"demo\"\ncpp_standard = 23\n");
    dir.write(".clang-format", "BasedOnStyle: LLVM\n");
}

std::expected<void, error::Error> format_in(const std::filesystem::path& dir,
                                            const std::vector<std::string>& args = {}) {
    const ScopedCwd cwd(dir);
    return cmd::run_format(args);
}

}  // namespace

TEST_CASE("format_sources lists only the project's own sources", "[format]") {
    const TempDir dir;
    for (const auto* own :
         {"main.cpp", "include/demo/demo.hpp", "src/apps/demo/demo.cpp", "src/libs/a/a.cppm",
          "src/libs/deps/deps.cpp", "src/tests/a_test.cc"}) {
        dir.write(own, "");
    }
    for (const auto* foreign :
         {"CMakeLists.txt", "src/libs/a/notes.md", "build/Debug/gen.cpp", "third_party/x/x.cpp",
          ".cup/templates/k/source.cpp", "src/.cache/c.cpp", "src/libs/.old/o.cpp",
          "src/libs/a/vendor/v.h", "out/CMakeCache.txt", "out/gen.cpp", "sub/.git", "sub/s.cpp"}) {
        dir.write(foreign, "");
    }

    const auto sources = cmd::format_sources(dir.path());
    REQUIRE(sources.has_value());
    std::vector<std::string> names;
    for (const auto& source : *sources) {
        names.push_back(source.generic_string());
    }
    REQUIRE(names == std::vector<std::string>{"include/demo/demo.hpp", "main.cpp",
                                              "src/apps/demo/demo.cpp", "src/libs/a/a.cppm",
                                              "src/libs/deps/deps.cpp", "src/tests/a_test.cc"});
}

TEST_CASE("format_sources reports a directory it can't list", "[format]") {
    const TempDir dir;
    REQUIRE_FALSE(cmd::format_sources(dir.path() / "missing").has_value());
}

TEST_CASE("run_format rewrites only the unformatted files, from any subdirectory", "[format]") {
    const TempDir dir;
    write_project(dir);
    dir.write("src/a.cpp", "BAD");
    dir.write("src/b.cpp", "fine");
    dir.write("src/c.cpp", "BAD");
    dir.write("third_party/x.cpp", "BAD");
    FakeClangFormat tool;

    REQUIRE(format_in(dir.path() / "src").has_value());
    REQUIRE(tool.rewritten == std::vector<std::string>{"src/a.cpp", "src/c.cpp"});
    REQUIRE(read(dir.path() / "src/b.cpp") == "fine");
    REQUIRE(read(dir.path() / "third_party/x.cpp") == "BAD");

    REQUIRE(format_in(dir.path()).has_value());
    REQUIRE(tool.rewritten.size() == 2);
}

TEST_CASE("run_format --check fails on unformatted files and writes nothing", "[format]") {
    const TempDir dir;
    write_project(dir);
    dir.write("src/a.cpp", "BAD");
    dir.write("src/b.cpp", "fine");
    FakeClangFormat tool;

    const auto r = format_in(dir.path(), {"--check"});
    REQUIRE_FALSE(r.has_value());
    REQUIRE(r.error().message() == "1 file not formatted; run `cup format`");
    REQUIRE(tool.rewritten.empty());

    dir.write("src/a.cpp", "fine");
    REQUIRE(format_in(dir.path(), {"--check"}).has_value());
}

TEST_CASE("run_format splits a long file list over several command lines", "[format]") {
    const TempDir dir;
    write_project(dir);
    const std::string stem(100, 'f');
    for (int i = 0; i < 400; ++i) {
        dir.write(std::format("src/{}{}.cpp", stem, i), i % 100 == 0 ? "BAD" : "fine");
    }
    FakeClangFormat tool;

    REQUIRE(format_in(dir.path()).has_value());
    REQUIRE(tool.rewritten.size() == 4);
    REQUIRE(tool.longest_command <= 16 * 1024 + 1);
}

TEST_CASE("run_format without clang-format says how to get it and changes nothing", "[format]") {
    const TempDir dir;
    dir.write("cup.toml", "name = \"demo\"\ncpp_standard = 23\n");
    dir.write("a.cpp", "BAD");
    FakeClangFormat tool;
    tool.installed = false;

    const auto r = format_in(dir.path());
    REQUIRE_FALSE(r.has_value());
    REQUIRE(r.error().message().contains("clang-format not found"));
    REQUIRE(r.error().message().contains("apt install clang-format"));
    REQUIRE(read(dir.path() / "a.cpp") == "BAD");
    REQUIRE_FALSE(std::filesystem::exists(dir.path() / ".clang-format"));
}

TEST_CASE("run_format in a project without a style file", "[format]") {
    const TempDir dir;
    dir.write("cup.toml", "name = \"demo\"\ncpp_standard = 23\n");
    dir.write("a.cpp", "BAD");
    const FakeClangFormat tool;

    const auto r = format_in(dir.path(), {"--check"});
    REQUIRE_FALSE(r.has_value());
    REQUIRE(r.error().message().contains("no .clang-format"));
    REQUIRE_FALSE(std::filesystem::exists(dir.path() / ".clang-format"));

    REQUIRE(format_in(dir.path()).has_value());
    REQUIRE(std::filesystem::exists(dir.path() / ".clang-format"));
}

TEST_CASE("run_format uses a parent directory's style file rather than shadowing it", "[format]") {
    const TempDir dir;
    dir.write(".clang-format", "BasedOnStyle: GNU\n");
    dir.write("proj/cup.toml", "name = \"demo\"\ncpp_standard = 23\n");
    const FakeClangFormat tool;

    REQUIRE(format_in(dir.path() / "proj").has_value());
    REQUIRE_FALSE(std::filesystem::exists(dir.path() / "proj/.clang-format"));
}

TEST_CASE("run_format reports clang-format's own failures", "[format]") {
    const TempDir dir;
    write_project(dir);
    dir.write("a.cpp", "BAD");
    FakeClangFormat tool;

    SECTION("an invalid style file") { tool.style_valid = false; }
    SECTION("a file it can't write") { tool.can_write = false; }

    const auto r = format_in(dir.path());
    REQUIRE_FALSE(r.has_value());
    REQUIRE(r.error().message().starts_with("clang-format failed"));
    REQUIRE(read(dir.path() / "a.cpp") == "BAD");
}

TEST_CASE("run_format rejects unknown arguments and needs a project", "[format]") {
    const TempDir dir;
    const auto bad = format_in(dir.path(), {"--chekc"});
    REQUIRE_FALSE(bad.has_value());
    REQUIRE(bad.error().message().contains("unexpected argument: --chekc"));
    REQUIRE_FALSE(format_in(dir.path()).has_value());
}
