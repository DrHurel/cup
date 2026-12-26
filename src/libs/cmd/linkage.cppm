module;
#include <array>
#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>
export module cmd:linkage;

export import error;
export import project;

// How a project's apps, libs and dependencies are linked: cup.toml's [link]
// table, the --apps/--libs/--dependencies overrides the build commands take, and the arguments that carry
// the choice to cmake or make. Declarations only, defined in Linkage.cpp.
export namespace cmd {

// kLinkOptions are the flags every command taking a MODE accepts too. Exported
// so cmd:completion offers exactly what take_link_options parses.
inline constexpr std::array<std::string_view, 6> kLinkOptions{
    "--apps=static", "--apps=dynamic",         "--libs=static",
    "--libs=dynamic", "--dependencies=static", "--dependencies=dynamic"};

// take_link_options removes those options (joined, --libs=dynamic, or followed
// by their value, --libs dynamic) from args, applies them over link, and returns
// the arguments left. It stops at "--": what follows belongs to the program
// `cup run` starts.
[[nodiscard]] std::expected<std::vector<std::string>, error::Error> take_link_options(
    std::span<const std::string> args, project::LinkConfig& link);

// check_link rejects static apps combined with dynamic libs or dependencies: a
// fully static executable cannot load a shared library.
[[nodiscard]] std::expected<void, error::Error> check_link(const project::LinkConfig& link);

// cmake_link_args writes the project's link choice to dir/cup-link.cmake and
// returns the arguments that make CMake include it from project(). The choice
// lives in that file, not in the cache, so dropping it (or an override given for
// one build) restores the project's own behaviour on the next configure. With
// nothing chosen, now or before, it writes nothing and returns no argument.
[[nodiscard]] std::expected<std::vector<std::string>, error::Error> cmake_link_args(
    const project::Project& proj, const std::filesystem::path& dir);

// make_link_args returns the make variables carrying the choice, or an error
// when the project's Makefile does not read them (it predates them, or is not
// cup's) and so would silently ignore a choice that differs from its default.
[[nodiscard]] std::expected<std::vector<std::string>, error::Error> make_link_args(
    const project::Project& proj);

}
