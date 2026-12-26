module;
#include <algorithm>
#include <array>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
module cmd;

import ui;
import scaffold;
import core;

namespace cmd {
namespace {

struct ImportStdGate {
    int major;
    int minor;
    std::string_view uuid;
};

// CMake rotates CMAKE_EXPERIMENTAL_CXX_IMPORT_STD's expected value on almost
// every release, by design (Help/dev/experimental.rst: it forces a fresh read
// of the experimental-feature docs each time), and exposes no command to
// query it. cup carries the versions it has confirmed against that file;
// resolve_import_std_gate reports a clear error for anything outside it
// rather than letting the CMake configure fail deep inside CXX_MODULE_STD
// with a cryptic message.
const std::array kImportStdGates{
    ImportStdGate{3, 30, "0e5b6991-d74f-4b3d-a41c-cf096e0b2508"},
    ImportStdGate{3, 31, "0e5b6991-d74f-4b3d-a41c-cf096e0b2508"},
    ImportStdGate{4, 0, "a9e1cf81-9932-4810-974b-6eccaf14e457"},
    ImportStdGate{4, 1, "d0edc3af-4c50-42ea-a356-e2862fe7a444"},
    ImportStdGate{4, 2, "d0edc3af-4c50-42ea-a356-e2862fe7a444"},
    ImportStdGate{4, 3, "451f2fe2-a8a2-47c3-bc32-94786d8fc91b"},
    ImportStdGate{4, 4, "f35a9ac6-8463-4d38-8eec-5d6008153e7d"},
};

// Parses the "cmake version X.Y[.Z]" line `cmake --version` prints first.
std::optional<std::pair<int, int>> parse_cmake_major_minor(std::string_view text) {
    constexpr std::string_view kMarker = "cmake version ";
    const auto pos = text.find(kMarker);
    if (pos == std::string_view::npos) {
        return std::nullopt;
    }
    std::string_view rest = text.substr(pos + kMarker.size());

    std::size_t i = 0;
    int major = 0;
    while (i < rest.size() && rest[i] >= '0' && rest[i] <= '9') {
        major = major * 10 + (rest[i] - '0');
        ++i;
    }
    if (i == 0 || i >= rest.size() || rest[i] != '.') {
        return std::nullopt;
    }
    ++i;

    const std::size_t minor_start = i;
    int minor = 0;
    while (i < rest.size() && rest[i] >= '0' && rest[i] <= '9') {
        minor = minor * 10 + (rest[i] - '0');
        ++i;
    }
    if (i == minor_start) {
        return std::nullopt;
    }
    return std::pair{major, minor};
}

// The first line of `cmake --version`'s output, for a readable error message.
std::string_view first_line(std::string_view text) {
    return text.substr(0, text.find('\n'));
}

std::string join(std::span<const std::string> args) {
    std::string out;
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (i > 0) {
            out += ' ';
        }
        out += args[i];
    }
    return out;
}

struct Sanitizer {
    std::string_view mode;
    std::string_view cmake_config;  // the mode, as CMake spells it in CMAKE_CXX_FLAGS_<CONFIG>
    std::string_view flags;
};

// The sanitizer modes' compiler flags. cup passes them on the command line
// rather than writing them into the project's build files, so a project
// scaffolded by an older cup, or adopted by `cup init`, gets the modes too.
// CMake and cup's Makefile both hand the compile flags to the link step as
// well, which is what pulls in the sanitizer runtime.
//
// ThreadSanitizer cannot be combined with AddressSanitizer, hence two modes.
// UBSan only prints by default: -fno-sanitize-recover makes a finding fail
// the test that hit it.
constexpr std::array kSanitizers{
    Sanitizer{"Asan", "ASAN",
              "-O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined "
              "-fno-sanitize-recover=all"},
    Sanitizer{"Tsan", "TSAN", "-O1 -g -fno-omit-frame-pointer -fsanitize=thread"},
};

// Added to the Asan flags in a modules project. GCC 15 crashes ("internal
// compiler error: in tree_node") writing the compiled interface of a module
// when these UBSan checks carry the data their report prints, and standard
// headers such as <functional> are enough to bring one in. Trapping keeps the
// checks without that data: a finding kills the program with SIGILL instead of
// printing a message.
constexpr std::string_view kModulesUbsanTrap =
    "-fsanitize-trap=shift,integer-divide-by-zero,signed-integer-overflow,return,unreachable";

// The entry of a sanitizer mode, or nullptr for any other mode.
const Sanitizer* find_sanitizer(std::string_view mode) {
    const auto found = std::ranges::find(kSanitizers, mode, &Sanitizer::mode);
    return found == kSanitizers.end() ? nullptr : std::to_address(found);
}

// The Makefile `make` would read in dir (it tries the names in this order),
// empty when there is none.
std::string read_makefile(const std::filesystem::path& dir) {
    for (const std::string_view name : {"GNUmakefile", "makefile", "Makefile"}) {
        if (std::ifstream in(dir / name, std::ios::binary); in) {
            return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        }
    }
    return {};
}

// The variables selecting mode on make's command line. A Makefile adopted by
// `cup init` may know nothing of the sanitizer modes: it would ignore them and
// build uninstrumented, so its tests would pass without checking anything.
// That is an error. Flags the Makefile defines itself win over cup's.
std::expected<std::vector<std::string>, error::Error> make_mode_args(const project::Project& proj,
                                                                     std::string_view mode) {
    std::vector args{std::format("MODE={}", mode)};
    const Sanitizer* sanitizer = find_sanitizer(mode);
    if (sanitizer == nullptr) {
        return args;
    }
    const std::string makefile = read_makefile(proj.root);
    const std::string variable = std::format("CXXFLAGS_{}", mode);
    if (makefile.contains("CXXFLAGS_$(MODE)")) {
        if (!makefile.contains(variable)) {
            args.push_back(std::format("{}={}", variable, sanitizer->flags));
        }
        return args;
    }
    if (makefile.contains(mode)) {
        return args;
    }
    return std::unexpected(error::Error(
        std::format("the Makefile has no {0} mode: compile and link with $(CXXFLAGS_$(MODE)), "
                    "or handle MODE={0} in it",
                    mode)));
}

// The sanitizers' runtimes do not work in a fully static executable: refused
// here, with the way out, rather than failing at the link step.
std::expected<void, error::Error> check_sanitizer_link(const project::Project& proj,
                                                       std::string_view mode) {
    if (find_sanitizer(mode) != nullptr && proj.config.link.apps == project::Linkage::kStatic) {
        return std::unexpected(error::Error(std::format(
            "{} cannot build static apps: add --apps=dynamic for this mode", mode)));
    }
    return {};
}

// run_make runs the project's Makefile for mode, with its link choice; an empty
// goal is the Makefile's default one.
std::expected<void, error::Error> run_make(const project::Project& proj, std::string_view mode,
                                           std::string_view goal) {
    if (auto checked = check_sanitizer_link(proj, mode); !checked.has_value()) {
        return checked;
    }
    auto link = make_link_args(proj);
    if (!link.has_value()) {
        return std::unexpected(std::move(link).error());
    }
    auto args = make_mode_args(proj, mode);
    if (!args.has_value()) {
        return std::unexpected(std::move(args).error());
    }
    args->insert(args->end(), link->begin(), link->end());
    if (!goal.empty()) {
        args->emplace_back(goal);
    }
    return run_shell(proj.root, "make", *args);
}

std::expected<void, error::Error> make_build(const project::Project& proj, std::string_view mode) {
    return run_make(proj, mode, {});
}

std::expected<void, error::Error> make_test(const project::Project& proj, std::string_view mode) {
    return run_make(proj, mode, "test");
}

}  // namespace

// run_shell is cmd's one call site reaching core::run_command,
// pairing it with the "run ..." status line the way Go's runCommand did in
// one step. core cannot log through ui itself: ui already
// imports core (is_tty / raw mode), so the reverse import would
// cycle. Exported (not file-local) so New.cpp/Add.cpp/Docker.cpp reuse the
// same logging wrapper instead of calling core::run_command bare.
std::expected<void, error::Error> run_shell(const std::filesystem::path& dir, std::string_view name,
                                            std::span<const std::string> args) {
    ui::running(std::string(name) + " " + join(args));
    return core::run_command(dir, name, args);
}

std::optional<std::string> import_std_gate_uuid(std::string_view cmake_version_output) {
    const auto parsed = parse_cmake_major_minor(cmake_version_output);
    if (!parsed.has_value()) {
        return std::nullopt;
    }
    const auto [major, minor] = *parsed;
    for (const auto& gate : kImportStdGates) {
        if (gate.major == major && gate.minor == minor) {
            return std::string(gate.uuid);
        }
    }
    return std::nullopt;
}

std::expected<std::string, error::Error> resolve_import_std_gate(const std::filesystem::path& dir) {
    const std::vector<std::string> version_args{"--version"};
    auto version_output = core::capture_command(dir, "cmake", version_args);
    if (!version_output.has_value()) {
        return std::unexpected(std::move(version_output).error());
    }
    if (auto uuid = import_std_gate_uuid(*version_output); uuid.has_value()) {
        return *std::move(uuid);
    }
    return std::unexpected(error::Error(std::format(
        "{}: cup doesn't recognise this CMake release's `import std` gate value yet "
        "(CMAKE_EXPERIMENTAL_CXX_IMPORT_STD, which CMake rotates almost every release). "
        "Set std_module = false in cup.toml to build without `import std;`, or update cup.",
        first_line(*version_output))));
}

std::pair<std::string, std::span<const std::string>> parse_mode(std::span<const std::string> args) {
    if (!args.empty()) {
        for (const auto& mode : kBuildModes) {
            if (args[0] == mode) {
                return {std::string(mode), args.subspan(1)};
            }
        }
    }
    return {"Debug", args};
}

std::string sanitizer_flags(const project::Config& cfg, std::string_view mode) {
    const Sanitizer* sanitizer = find_sanitizer(mode);
    if (sanitizer == nullptr) {
        return {};
    }
    std::string flags(sanitizer->flags);
    if (sanitizer->mode == "Asan" && cfg.uses_modules()) {
        flags += std::format(" {}", kModulesUbsanTrap);
    }
    return flags;
}

std::filesystem::path build_dir(const project::Project& proj, std::string_view mode) {
    return proj.path("build", mode);
}

std::expected<void, error::Error> configure(const project::Project& proj, std::string_view mode) {
    if (auto checked = check_sanitizer_link(proj, mode); !checked.has_value()) {
        return checked;
    }
    if (proj.uses_make()) {
        if (auto link = make_link_args(proj); !link.has_value()) {
            return std::unexpected(std::move(link).error());
        }
        ui::skipped("make needs no configure step");
        return {};
    }
    std::vector<std::string> args{
        "-G", "Ninja",
        std::format("-DCMAKE_BUILD_TYPE={}", mode),
    };
    if (const Sanitizer* sanitizer = find_sanitizer(mode); sanitizer != nullptr) {
        const std::string_view config = sanitizer->cmake_config;
        const std::string flags = sanitizer_flags(proj.config, mode);
        args.push_back(std::format("-DCMAKE_C_FLAGS_{}={}", config, flags));
        args.push_back(std::format("-DCMAKE_CXX_FLAGS_{}={}", config, flags));
        // A C++-only project never reads the C flags; that is no mistake.
        args.emplace_back("--no-warn-unused-cli");
    }
    // The gate must be set before CMakeLists.txt's project() call, so it goes
    // in as a -D rather than a committed `set()` — that also lets it track
    // whichever CMake is actually installed instead of going stale the moment
    // it differs from the one cup last hardcoded a value for.
    if (proj.config.uses_std_module()) {
        auto uuid = resolve_import_std_gate(proj.root);
        if (!uuid.has_value()) {
            return std::unexpected(std::move(uuid).error());
        }
        args.push_back(std::format("-DCMAKE_EXPERIMENTAL_CXX_IMPORT_STD={}", *uuid));
    }
    auto link = cmake_link_args(proj, build_dir(proj, mode));
    if (!link.has_value()) {
        return std::unexpected(std::move(link).error());
    }
    args.insert(args.end(), link->begin(), link->end());
    args.emplace_back("-S");
    args.push_back(proj.root.string());
    args.emplace_back("-B");
    args.push_back(build_dir(proj, mode).string());
    return run_shell(proj.root, "cmake", args);
}

std::expected<void, error::Error> build(const project::Project& proj, std::string_view mode) {
    if (proj.uses_make()) {
        return make_build(proj, mode);
    }
    if (auto configured = configure(proj, mode); !configured.has_value()) {
        return configured;
    }
    const std::vector<std::string> args{"--build", build_dir(proj, mode).string()};
    return run_shell(proj.root, "cmake", args);
}

// Neither run_configure/run_build/run_test nor rebuild/retest have any
// legitimate use for a leftover token after the mode — unlike run_run, whose
// `rest` carries the app name / `--`-separated program args. Silently
// dropping it would let a mistyped flag pass as if it were accepted.
std::expected<void, error::Error> reject_trailing_args(std::span<const std::string> rest) {
    if (!rest.empty()) {
        return std::unexpected(
            error::Error(std::format("unexpected argument(s): {}", join(rest))));
    }
    return {};
}

std::expected<void, error::Error> run_configure(std::span<const std::string> args) {
    auto proj = project::find();
    if (!proj.has_value()) {
        return std::unexpected(std::move(proj).error());
    }
    const auto kept = take_link_options(args, proj->config.link);
    if (!kept.has_value()) {
        return std::unexpected(kept.error());
    }
    const auto [mode, rest] = parse_mode(*kept);
    if (auto checked = reject_trailing_args(rest); !checked.has_value()) {
        return checked;
    }
    return configure(*proj, mode);
}

std::expected<void, error::Error> run_build(std::span<const std::string> args) {
    auto proj = project::find();
    if (!proj.has_value()) {
        return std::unexpected(std::move(proj).error());
    }
    const auto kept = take_link_options(args, proj->config.link);
    if (!kept.has_value()) {
        return std::unexpected(kept.error());
    }
    const auto [mode, rest] = parse_mode(*kept);
    if (auto checked = reject_trailing_args(rest); !checked.has_value()) {
        return checked;
    }
    return build(*proj, mode);
}

std::expected<void, error::Error> run_test(std::span<const std::string> args) {
    auto proj = project::find();
    if (!proj.has_value()) {
        return std::unexpected(std::move(proj).error());
    }
    const auto kept = take_link_options(args, proj->config.link);
    if (!kept.has_value()) {
        return std::unexpected(kept.error());
    }
    const auto [mode, rest] = parse_mode(*kept);
    if (auto checked = reject_trailing_args(rest); !checked.has_value()) {
        return checked;
    }
    if (proj->uses_make()) {
        return make_test(*proj, mode);
    }
    if (auto built = build(*proj, mode); !built.has_value()) {
        return built;
    }
    const std::vector<std::string> args_ctest{"--test-dir", build_dir(*proj, mode).string(),
                                               "--output-on-failure"};
    return run_shell(proj->root, "ctest", args_ctest);
}

std::expected<std::pair<std::string, std::vector<std::string>>, error::Error> resolve_app(
    const project::Project& proj, std::span<const std::string> rest) {
    const std::vector<std::string> apps = scaffold::list_subdirs(proj.src() / "apps");
    if (apps.empty()) {
        return std::unexpected(error::Error("no apps to run (add one with `cup add app`)"));
    }

    std::string app_name;
    std::size_t consumed = 0;
    if (!rest.empty() && rest[0] != "--") {
        app_name = rest[0];
        consumed = 1;
        if (std::ranges::find(apps, app_name) == apps.end()) {
            return std::unexpected(error::Error(
                std::format("no such app \"{}\" (available: {})", app_name, join(apps))));
        }
    } else if (apps.size() == 1) {
        app_name = apps[0];
    } else {
        auto chosen = ui::select_one("which app?", apps, apps[0]);
        if (!chosen.has_value()) {
            return std::unexpected(std::move(chosen).error());
        }
        app_name = *std::move(chosen);
    }

    std::vector<std::string> remaining(rest.begin() + static_cast<std::ptrdiff_t>(consumed), rest.end());
    if (!remaining.empty() && remaining[0] == "--") {
        remaining.erase(remaining.begin());
    }
    return std::pair{std::move(app_name), std::move(remaining)};
}

std::expected<void, error::Error> run_run(std::span<const std::string> args) {
    auto proj = project::find();
    if (!proj.has_value()) {
        return std::unexpected(std::move(proj).error());
    }
    const auto kept = take_link_options(args, proj->config.link);
    if (!kept.has_value()) {
        return std::unexpected(kept.error());
    }
    const auto [mode, rest] = parse_mode(*kept);

    auto resolved = resolve_app(*proj, rest);
    if (!resolved.has_value()) {
        return std::unexpected(std::move(resolved).error());
    }
    auto& [app_name, prog_args] = *resolved;

    if (auto built = build(*proj, mode); !built.has_value()) {
        return built;
    }

    return run_shell(proj->root, app_binary(*proj, mode, app_name).string(), prog_args);
}

std::filesystem::path app_binary(const project::Project& proj, std::string_view mode,
                                 std::string_view app) {
    // exe_suffix: the toolchain names the binary hello.exe on Windows.
    const std::filesystem::path file = std::string(app) + std::string(core::exe_suffix());
    const std::filesystem::path bin = build_dir(proj, mode) / "bin" / file;
    if (std::error_code ec; std::filesystem::exists(bin, ec)) {
        return bin;
    }
    const std::filesystem::path in_tree = build_dir(proj, mode) / "src" / "apps" / app / file;
    if (std::error_code ec; std::filesystem::exists(in_tree, ec)) {
        return in_tree;
    }
    return bin;
}

std::expected<void, error::Error> run_clean(std::span<const std::string> /*args*/) {
    auto proj = project::find();
    if (!proj.has_value()) {
        return std::unexpected(std::move(proj).error());
    }
    std::error_code ec;
    std::filesystem::remove_all(proj->path("build"), ec);
    if (ec) {
        return std::unexpected(error::Error(std::format("remove build/: {}", ec.message())));
    }
    ui::removed("build/");
    return {};
}

std::expected<void, error::Error> run_rebuild(std::span<const std::string> args) {
    if (auto cleaned = run_clean(std::span<const std::string>{}); !cleaned.has_value()) {
        return cleaned;
    }
    return run_build(args);
}

std::expected<void, error::Error> run_retest(std::span<const std::string> args) {
    if (auto cleaned = run_clean(std::span<const std::string>{}); !cleaned.has_value()) {
        return cleaned;
    }
    return run_test(args);
}

}
