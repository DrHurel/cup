module;
#include <algorithm>
#include <array>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
module cmd;

import core;
import project;
import scaffold;
import ui;

namespace cmd {
namespace {

constexpr std::string_view kClangFormat = "clang-format";
constexpr std::string_view kStyleFile = ".clang-format";

// clang-format looks for either name, in this order.
constexpr std::array<std::string_view, 2> kStyleFiles{kStyleFile, "_clang-format"};

constexpr std::array<std::string_view, 18> kSourceExtensions{
    ".c",   ".cc",  ".cpp", ".cxx",  ".c++", ".h",    ".hh",   ".hpp",  ".hxx",
    ".h++", ".ipp", ".inl", ".tpp",  ".ixx", ".mpp",  ".cppm", ".cxxm", ".ccm"};

// Bounds one clang-format command line: Windows caps it at 32K characters.
constexpr std::size_t kMaxBatchChars = 16 * 1024;

bool has_style_file(const std::filesystem::path& dir) {
    std::error_code ec;
    return std::ranges::any_of(kStyleFiles, [&dir, &ec](std::string_view name) {
        return std::filesystem::exists(dir / name, ec);
    });
}

// inherits_style_file reports whether clang-format would find a style file
// for root, which it looks for there and then in every parent directory.
bool inherits_style_file(const std::filesystem::path& root) {
    for (std::filesystem::path dir = root;; dir = dir.parent_path()) {
        if (has_style_file(dir)) {
            return true;
        }
        if (dir == dir.parent_path()) {
            return false;
        }
    }
}

bool is_source(const std::filesystem::path& path) {
    return std::ranges::contains(kSourceExtensions, path.extension().string());
}

// is_foreign_dir reports whether dir holds something other than the
// project's own sources (see format_sources).
bool is_foreign_dir(const std::filesystem::path& root, const std::filesystem::path& dir) {
    std::error_code ec;
    if (std::filesystem::exists(dir / ".git", ec) ||
        std::filesystem::exists(dir / "CMakeCache.txt", ec)) {
        return true;
    }
    const std::filesystem::path parent = dir.parent_path();
    const bool component = parent == root / "src" / "libs" || parent == root / "src" / "apps";
    return component ? dir.filename().string().starts_with('.') : skipped_dir(dir);
}

std::vector<std::string> with_files(std::vector<std::string> args,
                                    std::span<const std::string> files) {
    args.emplace_back("--");  // a file name may start with '-'
    args.insert(args.end(), files.begin(), files.end());
    return args;
}

// clang-format has already explained itself on stderr; the command line cup
// ran can name hundreds of files, so it is left out.
error::Error clang_format_failed() {
    return error::Error("clang-format failed (see its message above)");
}

// batches splits files into runs short enough for one command line.
std::vector<std::span<const std::string>> batches(std::span<const std::string> files) {
    std::vector<std::span<const std::string>> out;
    std::size_t start = 0;
    std::size_t chars = 0;
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (i > start && chars + files[i].size() > kMaxBatchChars) {
            out.push_back(files.subspan(start, i - start));
            start = i;
            chars = 0;
        }
        chars += files[i].size() + 1;
    }
    if (start < files.size()) {
        out.push_back(files.subspan(start));
    }
    return out;
}

// collect_unformatted appends to out the files clang-format would change.
// Its replacement list doesn't name the file each edit belongs to, so a group
// with edits is halved until each unformatted file stands alone; a group
// without any, the usual case, costs a single run.
std::expected<void, error::Error> collect_unformatted(const std::filesystem::path& root,
                                                      std::span<const std::string> files,
                                                      std::vector<std::string>& out) {
    const auto edits = core::capture_command(
        root, kClangFormat, with_files({"--style=file", "--output-replacements-xml"}, files));
    if (!edits.has_value()) {
        return std::unexpected(clang_format_failed());
    }
    if (!edits->contains("<replacement ")) {
        return {};
    }
    if (files.size() == 1) {
        out.push_back(files.front());
        return {};
    }
    const std::size_t half = files.size() / 2;
    if (auto first = collect_unformatted(root, files.first(half), out); !first.has_value()) {
        return first;
    }
    return collect_unformatted(root, files.subspan(half), out);
}

std::expected<void, error::Error> require_clang_format(const std::filesystem::path& root) {
    const std::vector<std::string> args{"--version"};
    if (core::capture_command(root, kClangFormat, args).has_value()) {
        return {};
    }
    return std::unexpected(error::Error(
        "clang-format not found: `cup format` needs it on PATH. Install it with your package "
        "manager:\n"
        "  Debian/Ubuntu  sudo apt install clang-format\n"
        "  Fedora         sudo dnf install clang-tools-extra\n"
        "  macOS          brew install clang-format\n"
        "  Windows        winget install LLVM.LLVM\n"
        "  any (pip)      pip install clang-format"));
}

std::string count_files(std::size_t n) {
    return std::format("{} file{}", n, n == 1 ? "" : "s");
}

std::expected<bool, error::Error> parse_check_flag(std::span<const std::string> args) {
    bool check = false;
    for (const std::string& arg : args) {
        if (arg != "--check") {
            return std::unexpected(error::Error(
                std::format("unexpected argument: {} (usage: cup format [--check])", arg)));
        }
        check = true;
    }
    return check;
}

}  // namespace

std::expected<void, error::Error> ensure_clang_format(const std::filesystem::path& root) {
    if (has_style_file(root)) {
        return {};
    }
    auto style = scaffold::render(root, "common", "project", "clang-format.tmpl", {});
    if (!style.has_value()) {
        return std::unexpected(std::move(style).error());
    }
    return scaffold::ensure_file(root, root / kStyleFile, *style);
}

std::expected<std::vector<std::filesystem::path>, error::Error> format_sources(
    const std::filesystem::path& root) {
    std::vector<std::filesystem::path> out;
    std::error_code ec;
    auto it = std::filesystem::recursive_directory_iterator(root, ec);
    const std::filesystem::recursive_directory_iterator end;
    while (!ec && it != end) {
        // Entry checks get their own error code: a file that vanished mid-scan
        // is no reason to stop.
        std::error_code entry_ec;
        if (it->is_symlink(entry_ec)) {
            it.disable_recursion_pending();
        } else if (it->is_directory(entry_ec)) {
            if (is_foreign_dir(root, it->path())) {
                it.disable_recursion_pending();
            }
        } else if (it->is_regular_file(entry_ec) && is_source(it->path())) {
            out.push_back(it->path().lexically_relative(root));
        }
        it.increment(ec);
    }
    if (ec) {
        // A partial list would let --check pass on files it never saw.
        return std::unexpected(
            error::Error(std::format("listing the project's sources: {}", ec.message())));
    }
    std::ranges::sort(out);
    return out;
}

std::expected<void, error::Error> run_format(std::span<const std::string> args) {
    const auto check = parse_check_flag(args);
    if (!check.has_value()) {
        return std::unexpected(check.error());
    }
    const auto proj = project::find();
    if (!proj.has_value()) {
        return std::unexpected(proj.error());
    }
    const auto& root = proj->root;
    if (auto found = require_clang_format(root); !found.has_value()) {
        return found;
    }
    if (!inherits_style_file(root)) {
        if (*check) {
            return std::unexpected(error::Error(
                "no .clang-format in this project: run `cup format` once to create one"));
        }
        if (auto style = ensure_clang_format(root); !style.has_value()) {
            return style;
        }
    }

    const auto sources = format_sources(root);
    if (!sources.has_value()) {
        return std::unexpected(sources.error());
    }
    std::vector<std::string> files;
    files.reserve(sources->size());
    for (const auto& source : *sources) {
        files.push_back(source.generic_string());
    }

    std::vector<std::string> unformatted;
    for (const auto batch : batches(files)) {
        if (auto collected = collect_unformatted(root, batch, unformatted); !collected.has_value()) {
            return collected;
        }
    }

    if (unformatted.empty()) {
        ui::success(std::format("{} already formatted.", count_files(files.size())));
        return {};
    }
    if (*check) {
        for (const std::string& file : unformatted) {
            ui::emit_line(file);
        }
        return std::unexpected(error::Error(
            std::format("{} not formatted; run `cup format`", count_files(unformatted.size()))));
    }
    for (const auto batch : batches(unformatted)) {
        if (!core::run_command(root, kClangFormat, with_files({"--style=file", "-i"}, batch))
                 .has_value()) {
            return std::unexpected(clang_format_failed());
        }
        for (const std::string& file : batch) {
            ui::updated(file);
        }
    }
    ui::success(std::format("{} formatted.", count_files(unformatted.size())));
    return {};
}

}
