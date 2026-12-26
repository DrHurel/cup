module;
#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <vector>
export module cmd:format;

export import error;

// Declarations only, defined in Format.cpp: the definitions import
// project, scaffold, core and ui, none of which this interface partition
// needs to expose.
export namespace cmd {

// ensure_clang_format writes cup's default .clang-format at root unless the
// project already has a style file there (.clang-format, or clang-format's
// alternative spelling _clang-format), which is never modified.
[[nodiscard]] std::expected<void, error::Error> ensure_clang_format(
    const std::filesystem::path& root);

// format_sources lists the project's own C and C++ sources, relative to root
// and sorted: everything outside skipped_dir trees, nested git repositories
// (submodules) and CMake build trees. A component directly under src/libs or
// src/apps counts as the project's own whatever its name. Symlinks are not
// followed. Exposed for testing, same reasoning as resolve_app.
[[nodiscard]] std::expected<std::vector<std::filesystem::path>, error::Error> format_sources(
    const std::filesystem::path& root);

// run_format rewrites the project's sources to its .clang-format style:
// `cup format [--check]`. With --check it changes nothing, lists the
// unformatted files and fails if there are any.
[[nodiscard]] std::expected<void, error::Error> run_format(std::span<const std::string> args);

}
