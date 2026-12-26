module;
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
module cmd;

import scaffold;
import ui;

namespace cmd {
namespace {

constexpr std::string_view kLinkFile = "cup-link.cmake";
constexpr std::string_view kMakeAppsVar = "CUP_LINK_APPS";
constexpr std::string_view kMakeLibsVar = "CUP_LINK_LIBS";
constexpr std::string_view kMakeDepsVar = "CUP_LINK_DEPENDENCIES";

constexpr std::string_view kLinkFileHeader =
    "# Written by cup from cup.toml's [link] table and the --apps, --libs and\n"
    "# --dependencies options; do not edit. Included by every project() call\n"
    "# (CMAKE_PROJECT_INCLUDE): the project's own, then each dependency's.\n"
    "\n"
    "# Lets the values below win over a dependency's option(BUILD_SHARED_LIBS ...),\n"
    "# even one asking for the policies of an old CMake.\n"
    "set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)\n"
    "\n"
    "string(FIND \"${PROJECT_SOURCE_DIR}/\" \"${CMAKE_SOURCE_DIR}/src/\" _cup_in_src)\n"
    "if(PROJECT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)\n";

// Between the part for the project itself and the one for a dependency built
// from source (third_party/ or FetchContent's directory).
constexpr std::string_view kDependencyBranch = "elseif(NOT _cup_in_src EQUAL 0)\n";
constexpr std::string_view kLinkFileFooter = "endif()\n";

// find_library takes the first suffix that matches, and some find modules only
// look at a variable of their own.
constexpr std::string_view kStaticPackages =
    "if(UNIX OR MINGW)\n"
    "  list(PREPEND CMAKE_FIND_LIBRARY_SUFFIXES .a)\n"
    "endif()\n"
    "foreach(_cup_package Boost OPENSSL Protobuf ZLIB)\n"
    "  set(${_cup_package}_USE_STATIC_LIBS ON)\n"
    "endforeach()\n";

constexpr std::string_view kStaticLibs = "set(BUILD_SHARED_LIBS OFF)\n";

// Position-independent code everywhere: a lib its own CMakeLists pins STATIC may
// still end up inside a shared one. A DLL exports nothing by default.
constexpr std::string_view kDynamicLibs =
    "set(BUILD_SHARED_LIBS ON)\n"
    "set(CMAKE_POSITION_INDEPENDENT_CODE ON)\n"
    "set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON)\n";

constexpr std::string_view kStaticApps =
    "if(APPLE)\n"
    "  message(FATAL_ERROR \"apps = \\\"static\\\": macOS has no fully static executables\")\n"
    "elseif(MSVC)\n"
    "  set(CMAKE_MSVC_RUNTIME_LIBRARY \"MultiThreaded$<$<CONFIG:Debug>:Debug>\")\n"
    "else()\n"
    "  add_link_options($<$<STREQUAL:$<TARGET_PROPERTY:TYPE>,EXECUTABLE>:-static>)\n"
    "endif()\n";

bool is(const std::optional<project::Linkage>& choice, project::Linkage wanted) {
    return choice.has_value() && *choice == wanted;
}

std::expected<void, error::Error> apply_link_option(std::string_view flag, std::string_view value,
                                                    project::LinkConfig& link) {
    const auto linkage = project::parse_linkage(value);
    if (!linkage.has_value()) {
        return std::unexpected(
            error::Error(std::format("{} \"{}\": want static or dynamic", flag, value)));
    }
    if (flag == "--apps") {
        link.apps = *linkage;
    } else if (flag == "--libs") {
        link.libs = *linkage;
    } else {
        link.dependencies = *linkage;
    }
    return {};
}

std::string read_link_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// forget_found_libraries drops the libraries find_library has cached, when the
// kind it looks for first changes: a cached path is never looked up again.
void forget_found_libraries(std::string_view before, std::string_view after,
                            std::vector<std::string>& args) {
    if (before.contains(kStaticPackages) != after.contains(kStaticPackages)) {
        args.insert(args.end(), {"-U*_LIBRARY", "-U*_LIBRARY_DEBUG", "-U*_LIBRARY_RELEASE"});
    }
}

std::expected<void, error::Error> write_link_file(const std::filesystem::path& path,
                                                  std::string_view content) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << content;
    out.close();
    if (!out) {
        return std::unexpected(error::Error(std::format("writing {}", path.string())));
    }
    return {};
}

// warn_pinned_libs names the libs whose CMakeLists says STATIC outright, which
// BUILD_SHARED_LIBS cannot change. cup scaffolded header libs that way before
// [link] existed.
void warn_pinned_libs(const project::Project& proj, const std::filesystem::path& dir) {
    static const std::regex kPinned(R"(^\s*add_library\(\s*(\S+)\s+STATIC\b)");
    for (const std::filesystem::path sub : scaffold::list_subdirs(dir)) {
        const std::filesystem::path cmake = dir / sub / "CMakeLists.txt";
        const auto lines = scaffold::read_file_lines(cmake).value_or(std::vector<std::string>{});
        for (const auto& line : lines) {
            if (std::smatch m; std::regex_search(line, m, kPinned)) {
                ui::skipped(std::format("lib {} stays static: remove STATIC from {} to let it follow "
                                        "the link choice",
                                        m[1].str(), rel_to(proj.root, cmake)));
            }
        }
        warn_pinned_libs(proj, dir / sub);
    }
}

}  // namespace

std::expected<std::vector<std::string>, error::Error> take_link_options(
    std::span<const std::string> args, project::LinkConfig& link) {
    std::vector<std::string> rest;
    std::size_t i = 0;
    while (i < args.size()) {
        const std::string_view arg = args[i];
        if (arg == "--") {
            rest.insert(rest.end(), args.begin() + static_cast<std::ptrdiff_t>(i), args.end());
            break;
        }
        ++i;
        const auto eq = arg.find('=');
        const std::string_view flag = arg.substr(0, eq);
        if (flag != "--apps" && flag != "--libs" && flag != "--dependencies") {
            rest.emplace_back(arg);
            continue;
        }
        std::string_view value;
        if (eq != std::string_view::npos) {
            value = arg.substr(eq + 1);
        } else if (i < args.size()) {
            value = args[i];
            ++i;
        } else {
            return std::unexpected(error::Error(std::format("{} needs a value", flag)));
        }
        if (auto applied = apply_link_option(flag, value, link); !applied.has_value()) {
            return std::unexpected(std::move(applied).error());
        }
    }
    return rest;
}

std::expected<void, error::Error> check_link(const project::LinkConfig& link) {
    if (!is(link.apps, project::Linkage::kStatic)) {
        return {};
    }
    const auto conflict = [](std::string_view kind) {
        return std::unexpected(error::Error(std::format(
            "static apps cannot use dynamic {0}: a fully static executable loads no shared "
            R"(library. Choose {0} = "static" or apps = "dynamic" (cup.toml's [link], or )"
            "--{0}/--apps)",
            kind)));
    };
    if (is(link.libs, project::Linkage::kDynamic)) {
        return conflict("libs");
    }
    if (is(link.dependencies, project::Linkage::kDynamic)) {
        return conflict("dependencies");
    }
    return {};
}

std::expected<std::vector<std::string>, error::Error> cmake_link_args(
    const project::Project& proj, const std::filesystem::path& dir) {
    const auto& link = proj.config.link;
    if (auto checked = check_link(link); !checked.has_value()) {
        return std::unexpected(std::move(checked).error());
    }

    const std::filesystem::path file = dir / kLinkFile;
    if (link.empty()) {
        // Only a tree an earlier choice configured has anything to undo.
        const std::string before = read_link_file(file);
        if (std::error_code ec; !std::filesystem::remove(file, ec)) {
            return std::vector<std::string>{};
        }
        std::vector<std::string> args{"-UCMAKE_PROJECT_INCLUDE"};
        forget_found_libraries(before, "", args);
        return args;
    }

    // A fully static executable needs static dependencies, asked for or not.
    const auto dependencies = is(link.apps, project::Linkage::kStatic)
                                  ? std::optional(project::Linkage::kStatic)
                                  : link.dependencies;

    std::string content(kLinkFileHeader);
    if (link.libs.has_value()) {
        content += is(link.libs, project::Linkage::kDynamic) ? kDynamicLibs : kStaticLibs;
    }
    if (is(link.apps, project::Linkage::kStatic)) {
        content += kStaticApps;
    }
    if (is(dependencies, project::Linkage::kStatic)) {
        content += kStaticPackages;
    }
    if (dependencies.has_value()) {
        content += kDependencyBranch;
        content += is(dependencies, project::Linkage::kDynamic) ? kDynamicLibs : kStaticLibs;
    }
    content += kLinkFileFooter;

    std::vector args{std::format("-DCMAKE_PROJECT_INCLUDE:FILEPATH={}", file.generic_string())};
    // Rewritten only when it changes, so that the same choice does not make the
    // build tool reconfigure.
    if (const std::string before = read_link_file(file); before != content) {
        forget_found_libraries(before, content, args);
        if (auto written = write_link_file(file, content); !written.has_value()) {
            return std::unexpected(std::move(written).error());
        }
    }
    if (is(link.libs, project::Linkage::kDynamic)) {
        warn_pinned_libs(proj, proj.src() / "libs");
    }
    return args;
}

std::expected<std::vector<std::string>, error::Error> make_link_args(const project::Project& proj) {
    const auto& link = proj.config.link;
    if (auto checked = check_link(link); !checked.has_value()) {
        return std::unexpected(std::move(checked).error());
    }

    std::vector<std::string> args;
    const auto add = [&args](std::string_view var, const std::optional<project::Linkage>& choice) {
        if (choice.has_value()) {
            args.push_back(std::format("{}={}", var, project::to_string(*choice)));
        }
    };
    add(kMakeAppsVar, link.apps);
    add(kMakeLibsVar, link.libs);
    add(kMakeDepsVar, link.dependencies);

    // Static libs, dynamic apps and dynamic dependencies are what any Makefile of cup's does already.
    if (const bool needs_support = is(link.apps, project::Linkage::kStatic) ||
                                   is(link.libs, project::Linkage::kDynamic) ||
                                   is(link.dependencies, project::Linkage::kStatic);
        needs_support) {
        const auto lines = scaffold::read_file_lines(proj.path("Makefile"))
                               .value_or(std::vector<std::string>{});
        bool supported = false;
        for (const auto& line : lines) {
            supported = supported || line.contains(kMakeDepsVar);
        }
        if (!supported) {
            return std::unexpected(error::Error(std::format(
                "the Makefile does not read {}, {} and {}, so it would ignore the link choice: "
                "update it from the one `cup new` generates",
                kMakeAppsVar, kMakeLibsVar, kMakeDepsVar)));
        }
    }
    return args;
}

}
