module;
#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <iterator>
#include <optional>
#include <regex>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
#include <cup/version.h>
module cmd;

import project;
import scaffold;
import ui;

namespace cmd {
namespace {

// cup's own version, stamped into the new cup.toml — see New.cpp's kCupVersion.
inline constexpr std::string_view kCupVersion = CUP_VERSION;

constexpr std::string_view kCMakeLists = "CMakeLists.txt";

// Directories never worth scanning for a project's own CMakeLists: build
// trees, vendored dependencies, and dot-directories (.git, .cache, ...).
// Their CMakeLists say what *someone else's* code needs, not this project.
bool skipped_dir(const std::filesystem::path& dir) {
    const std::string name = dir.filename().string();
    if (name.empty() || name.front() == '.') {
        return true;
    }
    static constexpr std::array<std::string_view, 8> kSkip{
        "build", "_deps", "third_party", "thirdparty", "external", "extern", "vendor", "deps"};
    return std::ranges::find(kSkip, name) != kSkip.end() || name.starts_with("build-") ||
           name.starts_with("cmake-build-");
}

// Bounds the scan so a huge tree (a monorepo, a vendored SDK under an
// unexpected name) can't make `cup init` crawl.
constexpr std::size_t kMaxScannedFiles = 256;

std::optional<std::string> slurp(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// max_standard folds every regex match's first capture through
// parse_std_token, keeping the newest supported standard.
int max_standard(std::string_view text, const std::regex& re) {
    int best = 0;
    const std::string s(text);
    for (auto it = std::sregex_iterator(s.begin(), s.end(), re); it != std::sregex_iterator();
         ++it) {
        if (const auto std = parse_std_token((*it)[1].str()); std.has_value()) {
            best = std::max(best, *std);
        }
    }
    return best;
}

// -std=c++17, -std=gnu++2a, /std:c++20 (MSVC) — shared by both detectors.
const std::regex& std_flag_re() {
    static const std::regex re(R"([-/]std[=:](?:c|gnu)\+\+([0-9][0-9a-z]))", std::regex::icase);
    return re;
}

// CMAKE_CXX_STANDARD 17 / CXX_STANDARD 17 (set_target_properties), quoted or
// not.
const std::regex& standard_var_re() {
    static const std::regex re(R"(CXX_STANDARD["\s]+"?([0-9][0-9a-z]))", std::regex::icase);
    return re;
}

// cxx_std_17 compile features.
const std::regex& feature_re() {
    static const std::regex re(R"(cxx_std_([0-9][0-9]))", std::regex::icase);
    return re;
}

// mask_comments blanks every '#' comment (CMake and Make share the syntax),
// so a commented-out `# set(CMAKE_CXX_STANDARD 11)` doesn't count. The result
// has the text's own length: a match in it sits at the same offset in the text.
std::string mask_comments(std::string_view text) {
    std::string code(text);
    bool in_comment = false;
    for (char& c : code) {
        if (c == '\n') {
            in_comment = false;
        } else if (c == '#') {
            in_comment = true;
        }
        if (in_comment) {
            c = ' ';
        }
    }
    return code;
}

// raise_matches rewrites every standard re captures outside comments that is
// older than target. A captured token and a standard are both two characters,
// so offsets into the masked copy stay valid as the text is edited.
void raise_matches(std::string& text, const std::regex& re, int target) {
    const std::string code = mask_comments(text);
    for (auto it = std::sregex_iterator(code.begin(), code.end(), re);
         it != std::sregex_iterator(); ++it) {
        if (const auto std = parse_std_token((*it)[1].str()); std.has_value() && *std < target) {
            text.replace(static_cast<std::size_t>(it->position(1)),
                         static_cast<std::size_t>(it->length(1)), std::to_string(target));
        }
    }
}

// has_build_file reports whether root already holds tool's build file.
bool has_build_file(const std::filesystem::path& root, std::string_view tool) {
    std::error_code ec;
    if (tool == project::kToolCMake) {
        return std::filesystem::is_regular_file(root / kCMakeLists, ec);
    }
    return project_makefile(root).has_value();
}

// InitOptions is `cup init`'s parsed command line.
struct InitOptions {
    std::string name;
    std::optional<int> standard;
    std::string build_tool;
};

// is_flag reports whether arg is flag, bare (--std) or with a joined value
// (--std=23).
bool is_flag(std::string_view arg, std::string_view flag) {
    return arg.starts_with(flag) && (arg.size() == flag.size() || arg[flag.size()] == '=');
}

std::expected<void, error::Error> set_standard(InitOptions& opts, std::string_view value) {
    auto parsed = scaffold::parse_std(value);
    if (!parsed.has_value()) {
        return std::unexpected(std::move(parsed).error());
    }
    opts.standard = *parsed;
    return {};
}

std::expected<void, error::Error> set_build_tool(InitOptions& opts, std::string_view value) {
    if (value != project::kToolCMake && value != project::kToolMake) {
        return std::unexpected(error::Error(std::format("--build-tool \"{}\": must be {} or {}",
                                                        value, project::kToolCMake,
                                                        project::kToolMake)));
    }
    opts.build_tool = std::string(value);
    return {};
}

// set_name takes the one positional argument, the project name.
std::expected<void, error::Error> set_name(InitOptions& opts, std::string_view arg) {
    if (arg.starts_with("-")) {
        return std::unexpected(error::Error(std::format("unknown flag: {}", arg)));
    }
    if (!opts.name.empty()) {
        return std::unexpected(error::Error(std::format("unexpected argument: {}", arg)));
    }
    opts.name = std::string(arg);
    return {};
}

std::expected<InitOptions, error::Error> parse_init_args(std::span<const std::string> args) {
    InitOptions opts;
    std::size_t i = 0;
    while (i < args.size()) {
        const std::string_view arg = args[i];
        // A flag's value is joined (--std=23) or the next argument (--std 23),
        // which this consumes.
        const auto value_of =
            [&i, args, arg](std::string_view flag) -> std::expected<std::string, error::Error> {
            if (arg.size() > flag.size()) {
                return std::string(arg.substr(flag.size() + 1));
            }
            if (i + 1 >= args.size()) {
                return std::unexpected(error::Error(std::format("{} needs a value", flag)));
            }
            ++i;
            return args[i];
        };

        std::expected<void, error::Error> applied;
        if (is_flag(arg, "--std")) {
            applied = value_of("--std").and_then(
                [&opts](const std::string& value) { return set_standard(opts, value); });
        } else if (is_flag(arg, "--build-tool")) {
            applied = value_of("--build-tool").and_then(
                [&opts](const std::string& value) { return set_build_tool(opts, value); });
        } else {
            applied = set_name(opts, arg);
        }
        if (!applied.has_value()) {
            return std::unexpected(std::move(applied).error());
        }
        ++i;
    }
    return opts;
}

// resolve_name picks the project name: an explicit argument (validated, as
// `cup new` does), else the detected project() name, else the directory's
// own name made into an identifier — prompting only if none of those is a
// valid identifier.
std::expected<std::string, error::Error> resolve_name(const InitOptions& opts,
                                                      const Detected& detected,
                                                      const std::filesystem::path& root) {
    if (!opts.name.empty()) {
        return resolve_project_name(std::span<const std::string>(&opts.name, 1));
    }
    for (const std::string& candidate :
         {detected.name, sanitize_ident(root.filename().string())}) {
        if (!candidate.empty() && scaffold::validate_ident(candidate).has_value()) {
            ui::detected(std::format("project name \"{}\"", candidate));
            return candidate;
        }
    }
    return resolve_project_name({});
}

std::expected<int, error::Error> resolve_standard(const InitOptions& opts, const Detected& detected,
                                                  std::string_view tool) {
    int std = opts.standard.value_or(detected.standard);
    if (std == 0) {
        auto chosen = choose_standard(tool);
        if (!chosen.has_value()) {
            return std::unexpected(std::move(chosen).error());
        }
        std = *chosen;
    } else if (!opts.standard.has_value()) {
        ui::detected(scaffold::std_label(std));
    }
    // cup's Make backend is the headers family only (see standard_choices):
    // it scaffolds no modules, so a C++20/23 project has to come in as CMake.
    if (tool == project::kToolMake && scaffold::uses_modules(std)) {
        return std::unexpected(error::Error(std::format(
            "{} with make: cup's Make backend supports C++11/14/17 only — pass "
            "--std 17 (or lower), or use --build-tool cmake",
            scaffold::std_label(std))));
    }
    return std;
}

// wire_cmake hooks an existing CMake build into cup without restructuring
// it: an empty compiler-guard block (so `cup compiler set` works), and the
// src/libs + src/apps directories `cup add` registers into — but only where
// they don't already exist, so an existing src/ layout is never wired twice
// (a second add_subdirectory of the same directory is a CMake error).
std::expected<void, error::Error> wire_cmake(const project::Project& proj) {
    const auto& root = proj.root;
    const std::filesystem::path cmake = root / kCMakeLists;

    auto text = slurp(cmake);
    if (!text.has_value()) {
        return std::unexpected(error::Error(std::format("reading {}", cmake.string())));
    }
    if (text->contains(scaffold::kGuardStart)) {
        ui::skipped("CMakeLists.txt already has a compiler-guard block");
    } else if (auto guarded = with_compiler_guard(*text); guarded.has_value()) {
        std::ofstream out(cmake, std::ios::binary | std::ios::trunc);
        out << *guarded;
        if (!out) {
            return std::unexpected(error::Error(std::format("writing {}", cmake.string())));
        }
        ui::updated("CMakeLists.txt  (compiler guard)");
    } else {
        ui::skipped("CMakeLists.txt has no project() call to anchor a compiler guard to; "
                    "`cup compiler set` will need one");
    }

    // libs before apps: an app links the libs, so they are configured first.
    for (const std::string_view sub : {"libs", "apps"}) {
        const std::filesystem::path dir = proj.src() / sub;
        const std::string label = std::format("src/{}", sub);
        if (std::error_code ec; std::filesystem::exists(dir, ec)) {
            if (std::filesystem::exists(dir / kCMakeLists, ec)) {
                ui::skipped(std::format("{} already exists — `cup add` registers into its "
                                        "CMakeLists.txt",
                                        label));
            } else {
                ui::skipped(std::format("{} already exists without a CMakeLists.txt — add one "
                                        "(and add_subdirectory it) to use `cup add` there",
                                        label));
            }
            continue;
        }
        if (auto made = scaffold::ensure_file(root, dir / kCMakeLists, ""); !made.has_value()) {
            return made;
        }
        if (auto wired =
                scaffold::ensure_line(root, cmake, std::format("add_subdirectory({})", label));
            !wired.has_value()) {
            return wired;
        }
    }
    return {};
}

}  // namespace

std::optional<int> parse_std_token(std::string_view token) {
    std::string t(token);
    std::ranges::transform(t, t.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    // The pre-standardisation spellings GCC/Clang accept for each.
    static constexpr std::array<std::pair<std::string_view, int>, 10> kTokens{{
        {"11", 11}, {"0x", 11}, {"14", 14}, {"1y", 14}, {"17", 17},
        {"1z", 17}, {"20", 20}, {"2a", 20}, {"23", 23}, {"2b", 23},
    }};
    for (const auto& [spelling, std] : kTokens) {
        if (t == spelling) {
            return std;
        }
    }
    return std::nullopt;
}

int detect_cmake_standard(std::string_view text) {
    const std::string code = mask_comments(text);
    return std::max({max_standard(code, standard_var_re()), max_standard(code, feature_re()),
                     max_standard(code, std_flag_re())});
}

int detect_make_standard(std::string_view text) {
    return max_standard(mask_comments(text), std_flag_re());
}

std::string raise_cmake_standard(std::string_view text, int target) {
    std::string out(text);
    raise_matches(out, standard_var_re(), target);
    raise_matches(out, feature_re(), target);
    raise_matches(out, std_flag_re(), target);
    return out;
}

std::string raise_make_standard(std::string_view text, int target) {
    std::string out(text);
    raise_matches(out, std_flag_re(), target);
    return out;
}

std::vector<std::filesystem::path> project_cmakelists(const std::filesystem::path& root,
                                                      std::size_t max_files) {
    std::vector out{root / kCMakeLists};
    std::error_code ec;
    auto it = std::filesystem::recursive_directory_iterator(
        root, std::filesystem::directory_options::skip_permission_denied, ec);
    const std::filesystem::recursive_directory_iterator end;
    while (!ec && it != end && out.size() < max_files) {
        if (it->is_directory(ec)) {
            if (skipped_dir(it->path())) {
                it.disable_recursion_pending();
            }
        } else if (it->path().filename() == kCMakeLists && it->path().parent_path() != root) {
            out.push_back(it->path());
        }
        it.increment(ec);
    }
    return out;
}

std::optional<std::filesystem::path> project_makefile(const std::filesystem::path& root) {
    for (const std::string_view name : {"GNUmakefile", "makefile", "Makefile"}) {
        if (std::error_code ec; std::filesystem::is_regular_file(root / name, ec)) {
            return root / name;
        }
    }
    return std::nullopt;
}

std::string detect_cmake_name(std::string_view text) {
    static const std::regex project_call(R"(^[ \t]*project[ \t]*\([ \t\r\n]*([A-Za-z_][A-Za-z0-9_.+-]*))",
                                         std::regex::icase | std::regex::multiline);
    const std::string s(text);
    if (std::smatch m; std::regex_search(s, m, project_call)) {
        return m[1].str();
    }
    return "";
}

std::string sanitize_ident(std::string_view raw) {
    std::string out;
    out.reserve(raw.size() + 1);
    for (const char c : raw) {
        const auto u = static_cast<unsigned char>(c);
        out += (std::isalnum(u) != 0 || c == '_') ? c : '_';
    }
    if (!out.empty() && std::isdigit(static_cast<unsigned char>(out.front())) != 0) {
        out.insert(out.begin(), '_');
    }
    return out;
}

// closing_paren finds the ')' closing a call whose arguments start at open:
// the first one outside a quoted argument (DESCRIPTION "a tool (fast)" holds
// one that isn't), npos if there is none.
std::size_t closing_paren(std::string_view s, std::size_t open) {
    bool quoted = false;
    bool escaped = false;
    for (std::size_t i = open; i < s.size(); ++i) {
        if (escaped) {
            escaped = false;  // an escaped character, \" included
        } else if (quoted && s[i] == '\\') {
            escaped = true;
        } else if (s[i] == '"') {
            quoted = !quoted;
        } else if (!quoted && s[i] == ')') {
            return i;
        }
    }
    return std::string_view::npos;
}

std::optional<std::string> with_compiler_guard(std::string_view text) {
    static const std::regex project_call(R"(^[ \t]*project[ \t]*\()",
                                         std::regex::icase | std::regex::multiline);
    const std::string s(text);
    std::smatch m;
    if (!std::regex_search(s, m, project_call)) {
        return std::nullopt;
    }
    // project(...) may span several lines; the guard goes after the line
    // holding its closing parenthesis.
    const std::size_t close =
        closing_paren(s, static_cast<std::size_t>(m.position(0) + m.length(0)));
    if (close == std::string::npos) {
        return std::nullopt;
    }
    auto eol = s.find('\n', close);
    eol = eol == std::string::npos ? s.size() : eol + 1;
    std::string out = s.substr(0, eol);
    if (!out.empty() && out.back() != '\n') {
        out += '\n';
    }
    out += '\n';
    out += scaffold::compiler_guard(0, 0);
    out += "\n\n";
    out += s.substr(eol);
    return out;
}

Detected detect_project(const std::filesystem::path& root) {
    Detected d;
    if (std::error_code ec; std::filesystem::is_regular_file(root / kCMakeLists, ec)) {
        d.build_tool = std::string(project::kToolCMake);
        const auto root_text = slurp(root / kCMakeLists).value_or("");
        d.name = detect_cmake_name(root_text);
        for (const auto& file : project_cmakelists(root, kMaxScannedFiles)) {
            d.standard = std::max(d.standard, detect_cmake_standard(slurp(file).value_or("")));
        }
        return d;
    }
    if (const auto makefile = project_makefile(root); makefile.has_value()) {
        d.build_tool = std::string(project::kToolMake);
        d.standard = detect_make_standard(slurp(*makefile).value_or(""));
    }
    return d;
}

// resolve_build_tool picks the build tool: --build-tool, else the detected one
// (announced), else a prompt.
std::expected<std::string, error::Error> resolve_build_tool(const InitOptions& opts,
                                                            const Detected& detected) {
    if (!opts.build_tool.empty()) {
        return opts.build_tool;
    }
    if (!detected.build_tool.empty()) {
        ui::detected(std::format("a {} project", detected.build_tool));
        return detected.build_tool;
    }
    return choose_build_tool();
}

std::expected<void, error::Error> run_init(std::span<const std::string> args) {
    auto opts = parse_init_args(args);
    if (!opts.has_value()) {
        return std::unexpected(std::move(opts).error());
    }

    std::error_code ec;
    const std::filesystem::path root = std::filesystem::current_path(ec);
    if (ec) {
        return std::unexpected(
            error::Error(std::format("getting the working directory: {}", ec.message())));
    }
    if (std::filesystem::exists(root / project::kMarker, ec)) {
        return std::unexpected(error::Error(std::format(
            "{} already exists — this directory is already a cup project", project::kMarker)));
    }

    const Detected detected = detect_project(root);

    auto chosen_tool = resolve_build_tool(*opts, detected);
    if (!chosen_tool.has_value()) {
        return std::unexpected(std::move(chosen_tool).error());
    }
    const std::string tool = *std::move(chosen_tool);

    auto name = resolve_name(*opts, detected, root);
    if (!name.has_value()) {
        return std::unexpected(std::move(name).error());
    }
    auto std_choice = resolve_standard(*opts, detected, tool);
    if (!std_choice.has_value()) {
        return std::unexpected(std::move(std_choice).error());
    }

    // No [compiler] floors and no build image: an adopted project has never
    // been checked against either, so cup claims neither. `cup compiler set`
    // and `cup docker new` add them once the user knows what it builds with.
    const project::Project proj{
        root,
        project::Config{
            .name = *name,
            .cup_version = std::string(kCupVersion),
            .cpp_standard = *std_choice,
            .build_tool = tool,
        },
    };
    if (auto wrote = project::write_config(root, proj.config); !wrote.has_value()) {
        return std::unexpected(std::move(wrote).error());
    }
    ui::wrote(project::kMarker);

    // Adopting a project whose build file cup didn't write: wire into it.
    // Without one, scaffold the same tree `cup new` would.
    const bool adopting = has_build_file(root, tool);
    const std::string_view fam = proj.uses_make() ? project::kToolMake
                                                  : scaffold::family(*std_choice);
    if (!adopting) {
        if (auto tree = scaffold_project_tree(proj, *std_choice, 0, 0); !tree.has_value()) {
            return tree;
        }
    } else {
        if (proj.uses_make()) {
            ui::skipped("Makefile left as is — `cup build`/`cup test` run `make MODE=<mode>` "
                        "and `make MODE=<mode> test`");
        } else if (auto wired = wire_cmake(proj); !wired.has_value()) {
            return wired;
        }
        auto gitignore = scaffold::render(root, fam, "project", "gitignore.tmpl", {});
        if (!gitignore.has_value()) {
            return std::unexpected(std::move(gitignore).error());
        }
        if (auto merged = merge_gitignore(root, *gitignore); !merged.has_value()) {
            return merged;
        }
    }

    ui::success("done.");
    if (proj.uses_make() && adopting) {
        ui::next("cup build       # runs your Makefile (MODE=Debug)");
    } else {
        ui::next("cup add app     # scaffold an executable under src/apps");
        ui::next("cup build       # compile (Debug)");
    }
    ui::next("cup compiler set gcc <version>   # pin a minimum compiler (optional)");
    return {};
}

}
