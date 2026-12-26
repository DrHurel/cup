module;
#include <algorithm>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <iterator>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
module cmd;

import project;
import scaffold;
import ui;

namespace cmd {
namespace {

std::optional<std::string> read_whole_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

std::expected<void, error::Error> write_whole_file(const std::filesystem::path& path,
                                                   std::string_view content) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << content;
    out.close();
    if (!out) {
        return std::unexpected(error::Error(std::format("writing {}", path.string())));
    }
    return {};
}

// required_floors is the oldest GCC and Clang that build cfg's project at
// target. min_compilers' GCC 15 for C++23 is there for `import std;`; without
// the std module, GCC 14 is enough (README, "Toolchain requirements").
std::pair<int, int> required_floors(const project::Config& cfg, int target) {
    auto [gcc, clang] = scaffold::min_compilers(target);
    if (target == 23 && !cfg.uses_std_module()) {
        gcc = std::min(gcc, 14);
    }
    return {gcc, clang};
}

// StagedCopy is a throwaway copy of a project's tree, without its build/ and
// .git, removed on destruction. It sits in the project's own build/ rather than
// the system's temporary directory so that Docker can mount it wherever it can
// mount the project, and git commands run by the build still find the
// repository.
class StagedCopy {
public:
    explicit StagedCopy(const std::filesystem::path& root)
        : source_(root), build_(root / "build"), path_(build_ / "cup-upgrade") {}

    ~StagedCopy() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
        if (created_build_) {
            std::filesystem::remove(build_, ec);  // fails, as it should, unless empty
        }
    }
    StagedCopy(const StagedCopy&) = delete;
    StagedCopy& operator=(const StagedCopy&) = delete;

    [[nodiscard]] const std::filesystem::path& path() const { return path_; }

    [[nodiscard]] std::expected<void, error::Error> fill() {
        std::error_code ec;
        created_build_ = !std::filesystem::exists(build_, ec);
        std::filesystem::remove_all(path_, ec);  // left behind by an interrupted run
        if (!ec) {
            std::filesystem::create_directories(path_, ec);
        }
        auto it = ec ? std::filesystem::directory_iterator()
                     : std::filesystem::directory_iterator(source_, ec);
        while (!ec && it != std::filesystem::directory_iterator()) {
            if (const auto name = it->path().filename(); name != "build" && name != ".git") {
                std::filesystem::copy(it->path(), path_ / name,
                                      std::filesystem::copy_options::recursive |
                                          std::filesystem::copy_options::copy_symlinks,
                                      ec);
            }
            if (!ec) {
                it.increment(ec);
            }
        }
        if (ec) {
            return std::unexpected(error::Error(
                std::format("copying the project to {}: {}", path_.string(), ec.message())));
        }
        return {};
    }

private:
    std::filesystem::path source_;
    std::filesystem::path build_;
    std::filesystem::path path_;
    bool created_build_ = false;
};

// choose_target reads the standard to move to from args, or asks.
std::expected<int, error::Error> choose_target(const project::Config& cfg,
                                               std::span<const std::string> args) {
    if (args.size() > 1) {
        return std::unexpected(error::Error("usage: cup upgrade [std]"));
    }
    if (!args.empty()) {
        return scaffold::parse_std(args[0]);
    }
    const auto choices = upgrade_choices(cfg.standard());
    if (choices.empty()) {
        const std::string_view why =
            cfg.uses_modules() ? "the newest standard cup supports"
                               : "the newest standard for a headers project; C++20 and later would "
                                 "mean converting it to C++ modules, which cup does not do";
        return std::unexpected(error::Error(std::format(
            "nothing to upgrade to: {} is {}", scaffold::std_label(cfg.standard()), why)));
    }
    std::vector<std::string> labels;
    labels.reserve(choices.size());
    for (const int std : choices) {
        labels.push_back(scaffold::std_label(std));
    }
    auto choice = ui::select_one("upgrade to which c++ standard?", labels, labels.front());
    if (!choice.has_value()) {
        return std::unexpected(std::move(choice).error());
    }
    return scaffold::parse_std(*choice);
}

// drop_make_objects removes a Make project's per-mode build trees: make does
// not rebuild an object because the -std flag it was compiled with changed.
void drop_make_objects(const project::Project& proj) {
    for (const auto mode : kBuildModes) {
        std::error_code ec;
        if (std::filesystem::remove_all(build_dir(proj, mode), ec) > 0 && !ec) {
            ui::removed(std::format("build/{}  (compiled with the old standard)", mode));
        }
    }
}

}  // namespace

std::vector<int> upgrade_choices(int std) {
    std::vector<int> out;
    for (const int s : scaffold::kStandards) {
        if (s > std && scaffold::family(s) == scaffold::family(std)) {
            out.push_back(s);
        }
    }
    return out;
}

std::expected<void, error::Error> check_upgrade_target(const project::Config& cfg, int target) {
    const int current = cfg.standard();
    if (target == current) {
        return std::unexpected(error::Error(
            std::format("the project is already on {}", scaffold::std_label(current))));
    }
    if (target < current) {
        return std::unexpected(error::Error(
            std::format("{} is older than the project's {}: cup upgrade does not downgrade",
                        scaffold::std_label(target), scaffold::std_label(current))));
    }
    if (scaffold::family(target) != scaffold::family(current)) {
        return std::unexpected(error::Error(std::format(
            "{} would mean converting this {} project from headers to C++ modules, which cup "
            "upgrade does not do",
            scaffold::std_label(target), scaffold::std_label(current))));
    }

    const auto [gcc, clang] = required_floors(cfg, target);
    std::string needed;
    std::string raise;
    const auto require = [&](std::string_view name, std::optional<int> pinned, int required) {
        if (!pinned.has_value() || *pinned >= required) {
            return;
        }
        const std::string_view sep = needed.empty() ? "" : " and ";
        needed += std::format("{}{} >= {} (the project's floor is {})", sep, name, required, *pinned);
        raise += std::format("{}`cup compiler set {} {}`", sep, name, required);
    };
    require("gcc", cfg.compiler.gcc, gcc);
    require("clang", cfg.compiler.clang, clang);
    if (!needed.empty()) {
        return std::unexpected(error::Error(std::format("{} needs {}: raise it first with {}",
                                                        scaffold::std_label(target), needed,
                                                        raise)));
    }
    return {};
}

std::expected<std::vector<FileEdit>, error::Error> plan_upgrade(const project::Project& proj,
                                                                int target) {
    std::vector<std::filesystem::path> files;
    if (!proj.uses_make()) {
        files = project_cmakelists(proj.root, std::numeric_limits<std::size_t>::max());
    } else if (auto makefile = project_makefile(proj.root); makefile.has_value()) {
        files.push_back(*std::move(makefile));
    }

    std::vector<FileEdit> edits;
    int named = 0;  // the newest standard the build files name once upgraded
    for (const auto& path : files) {
        auto before = read_whole_file(path);
        if (!before.has_value()) {
            return std::unexpected(error::Error(std::format("reading {}", path.string())));
        }
        std::string after = proj.uses_make() ? raise_make_standard(*before, target)
                                             : raise_cmake_standard(*before, target);
        named = std::max(named, proj.uses_make() ? detect_make_standard(after)
                                                 : detect_cmake_standard(after));
        if (after != *before) {
            edits.push_back({.file = path.lexically_relative(proj.root),
                             .before = *std::move(before),
                             .after = std::move(after)});
        }
    }
    if (named < target) {
        return std::unexpected(error::Error(std::format(
            "found no C++ standard to upgrade in the project's {}: set one there first ({})",
            proj.uses_make() ? "Makefile" : "CMakeLists.txt files",
            proj.uses_make() ? std::format("-std=c++{}", proj.config.standard())
                             : std::format("set(CMAKE_CXX_STANDARD {})", proj.config.standard()))));
    }

    auto toml = read_whole_file(proj.path(project::kMarker));
    if (!toml.has_value()) {
        return std::unexpected(error::Error(std::format("reading {}", project::kMarker)));
    }
    project::Config cfg = proj.config;
    cfg.cpp_standard = target;
    edits.push_back({.file = std::filesystem::path(project::kMarker),
                     .before = *std::move(toml),
                     .after = project::to_toml(cfg)});
    return edits;
}

std::expected<void, error::Error> verify_upgrade(const project::Project& proj,
                                                 std::span<const FileEdit> edits) {
    StagedCopy copy(proj.root);
    if (auto filled = copy.fill(); !filled.has_value()) {
        return filled;
    }
    for (const auto& edit : edits) {
        // Replaced, not written through: a symlink would lead back to the original.
        std::error_code ec;
        std::filesystem::remove(copy.path() / edit.file, ec);
        if (auto wrote = write_whole_file(copy.path() / edit.file, edit.after);
            !wrote.has_value()) {
            return wrote;
        }
    }
    const project::Project staged{copy.path(), proj.config};
    return has_verify_target(staged, "") ? docker_verify(staged, "") : build(staged, "Debug");
}

std::expected<void, error::Error> commit_upgrade(const project::Project& proj,
                                                 std::span<const FileEdit> edits) {
    for (const auto& edit : edits) {
        if (read_whole_file(proj.root / edit.file) != edit.before) {
            return std::unexpected(error::Error(
                std::format("{} changed while the upgrade was being verified: run it again",
                            edit.file.generic_string())));
        }
    }
    for (const auto& edit : edits) {
        if (auto wrote = write_whole_file(proj.root / edit.file, edit.after); !wrote.has_value()) {
            for (const auto& undo : edits) {
                static_cast<void>(write_whole_file(proj.root / undo.file, undo.before));
            }
            return wrote;
        }
    }
    for (const auto& edit : edits) {
        ui::updated(edit.file.generic_string());
    }
    return {};
}

std::expected<void, error::Error> run_upgrade(std::span<const std::string> args) {
    auto proj = project::find();
    if (!proj.has_value()) {
        return std::unexpected(std::move(proj).error());
    }
    const auto target = choose_target(proj->config, args);
    if (!target.has_value()) {
        return std::unexpected(target.error());
    }
    if (auto checked = check_upgrade_target(proj->config, *target); !checked.has_value()) {
        return checked;
    }
    const auto edits = plan_upgrade(*proj, *target);
    if (!edits.has_value()) {
        return std::unexpected(edits.error());
    }

    const std::string label = scaffold::std_label(*target);
    ui::accent(std::format("building a copy of the project with {}", label));
    if (auto verified = verify_upgrade(*proj, *edits); !verified.has_value()) {
        ui::err(std::format("upgrade cancelled: the project did not build with {}; nothing was changed",
                            label));
        return verified;
    }
    if (auto committed = commit_upgrade(*proj, *edits); !committed.has_value()) {
        return committed;
    }
    if (proj->uses_make()) {
        drop_make_objects(*proj);
    }
    ui::success(std::format("done — {} is now on {} (was {}).", proj->config.name, label,
                            scaffold::std_label(proj->config.standard())));
    return {};
}

}
