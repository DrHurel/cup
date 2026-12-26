module;
#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <vector>
export module cmd:upgrade;

export import error;
export import project;

// Declarations only, defined in Upgrade.cpp. `cup upgrade` moves a project to
// a newer C++ standard within its template family. The new standard is built
// in a copy of the project first, so a standard the project does not compile
// with never reaches its files.
export namespace cmd {

// upgrade_choices lists the standards a project on std can move to, newest
// first: those above it in the same family (headers: C++11/14/17, modules:
// C++20/23).
[[nodiscard]] std::vector<int> upgrade_choices(int std);

// check_upgrade_target refuses a target that is not above cfg's standard, that
// is in the other family, or that needs a newer compiler than a floor pinned in
// cfg's [compiler] table.
[[nodiscard]] std::expected<void, error::Error> check_upgrade_target(const project::Config& cfg,
                                                                      int target);

// FileEdit is one planned rewrite: a file relative to the project root, its
// content when the upgrade was planned, and its new content.
struct FileEdit {
    std::filesystem::path file;
    std::string before;
    std::string after;
};

// plan_upgrade computes the edits moving proj to target — cup.toml and the
// build files naming an older standard — without writing any. It fails when no
// build file names a standard: there would be nothing to upgrade.
[[nodiscard]] std::expected<std::vector<FileEdit>, error::Error> plan_upgrade(
    const project::Project& proj, int target);

// verify_upgrade builds a copy of proj with edits applied: in the project's
// Docker build image when it has one, with the local toolchain otherwise. The
// copy lives under build/ and is removed afterwards.
[[nodiscard]] std::expected<void, error::Error> verify_upgrade(const project::Project& proj,
                                                                std::span<const FileEdit> edits);

// commit_upgrade writes edits to proj, all or none. It refuses if a file no
// longer has the content it was planned from.
[[nodiscard]] std::expected<void, error::Error> commit_upgrade(const project::Project& proj,
                                                                std::span<const FileEdit> edits);

// run_upgrade is `cup upgrade [std]`; without a standard it asks for one.
[[nodiscard]] std::expected<void, error::Error> run_upgrade(std::span<const std::string> args);

}
