module;
#include <algorithm>
#include <array>
#include <expected>
#include <filesystem>
#include <format>
#include <iterator>
#include <optional>
#include <regex>
#include <set>
#include <span>
#include <sstream>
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

constexpr std::array<std::string_view, 6> kScopes{
    "PUBLIC", "PRIVATE", "INTERFACE", "LINK_PUBLIC", "LINK_PRIVATE", "LINK_INTERFACE_LIBRARIES"};

bool is_scope(std::string_view word) { return std::ranges::contains(kScopes, word); }

// read_code returns a CMakeLists' text without its # comments.
std::string read_code(const std::filesystem::path& path) {
    std::string code;
    for (const auto& line : scaffold::read_file_lines(path).value_or(std::vector<std::string>{})) {
        code += line.substr(0, line.find('#'));
        code += '\n';
    }
    return code;
}

// link_calls returns the words of each target_link_libraries(<name> ...) call
// in code, the target name itself left out.
std::vector<std::vector<std::string>> link_calls(const std::string& code, std::string_view name) {
    static const std::regex kCall(R"(\btarget_link_libraries\s*\()", std::regex::icase);
    std::vector<std::vector<std::string>> calls;
    for (std::sregex_iterator it(code.begin(), code.end(), kCall), end; it != end; ++it) {
        const auto open = static_cast<std::size_t>(it->position() + it->length());
        std::istringstream words(code.substr(open, code.find(')', open) - open));
        std::string word;
        if (!(words >> word) || word != name) {
            continue;
        }
        auto& call = calls.emplace_back();
        while (words >> word) {
            call.push_back(word);
        }
    }
    return calls;
}

// link_line is the line wiring target to item. A lib passes its dependencies
// on: whoever imports or includes it needs what its interface names. CMake
// refuses to mix calls with and without a scope on one target, so a target
// already wired by hand without one keeps to that form.
std::string link_line(const Target& target, std::string_view item) {
    const auto calls = link_calls(read_code(target.cmake), target.name);
    if (std::ranges::any_of(calls, [](const auto& call) {
            return !call.empty() && !is_scope(call.front());
        })) {
        return std::format("target_link_libraries({} {})", target.name, item);
    }
    std::string_view scope = "PRIVATE";
    if (target.kind == "lib") {
        scope = target.interface ? "INTERFACE" : "PUBLIC";
    }
    return std::format("target_link_libraries({} {} {})", target.name, scope, item);
}

// own_lines returns the lines of target's CMakeLists.txt that wire it to
// exactly one item, and that item satisfies wanted — the form link_line writes.
template <typename Pred>
std::vector<std::string> own_lines(const Target& target, Pred wanted) {
    static const std::regex kLine(
        R"(^\s*target_link_libraries\(\s*(\S+)\s+(?:(?:PUBLIC|PRIVATE|INTERFACE)\s+)?([^\s()]+)\s*\)\s*$)");
    std::vector<std::string> found;
    for (const auto& line :
         scaffold::read_file_lines(target.cmake).value_or(std::vector<std::string>{})) {
        if (std::smatch m; std::regex_match(line, m, kLine) && m[1].str() == target.name &&
                           wanted(m[2].str()) && !std::ranges::contains(found, line)) {
            found.push_back(line);
        }
    }
    return found;
}

std::expected<void, error::Error> remove_lines(const project::Project& proj, const Target& target,
                                               const std::vector<std::string>& lines) {
    for (const auto& line : lines) {
        if (auto removed = scaffold::remove_line(proj.root, target.cmake, line);
            !removed.has_value()) {
            return std::unexpected(std::move(removed).error());
        }
    }
    return {};
}

const Target* find_target(std::span<const Target> targets, std::string_view name) {
    const auto it = std::ranges::find(targets, name, &Target::name);
    return it == targets.end() ? nullptr : &*it;
}

std::string join_names(const std::vector<std::string>& names) {
    std::string out;
    for (const auto& name : names) {
        if (!out.empty()) {
            out += ", ";
        }
        out += name;
    }
    return out.empty() ? "none" : out;
}

std::expected<Target, error::Error> require_target(std::span<const Target> targets,
                                                   std::string_view name) {
    if (const Target* found = find_target(targets, name); found != nullptr) {
        return *found;
    }
    std::vector<std::string> known;
    std::ranges::transform(targets, std::back_inserter(known), &Target::name);
    return std::unexpected(error::Error(
        std::format("no app, lib or test named \"{}\". Known: {}", name, join_names(known))));
}

// default_item is the CMake target a registered dependency is expected to
// provide: a package found on the system exports Name::Name by convention,
// while a project built from source defines a plain target of its own name.
std::string default_item(const Dependency& dep) {
    return dep.method == "apt-install" ? std::format("{0}::{0}", dep.name) : dep.name;
}

// third_party_item returns the CMake target the dependency registered as name
// is linked through, or nullopt when none is registered under that name.
std::optional<std::string> third_party_item(const project::Project& proj, std::string_view name) {
    const auto deps = discover_dependencies(proj);
    const auto it = std::ranges::find(deps, name, &Dependency::name);
    return it == deps.end() ? std::nullopt : std::optional(default_item(*it));
}

// reaches is true when from links to, directly or through other targets.
bool reaches(std::span<const Target> targets, const Target& from, std::string_view to) {
    std::vector<const Target*> pending{&from};
    std::set<std::string, std::less<>> seen;
    while (!pending.empty()) {
        const Target* current = pending.back();
        pending.pop_back();
        if (current->name == to) {
            return true;
        }
        if (!seen.insert(current->name).second) {
            continue;
        }
        for (const auto& item : linked_items(*current)) {
            if (const Target* next = find_target(targets, item); next != nullptr) {
                pending.push_back(next);
            }
        }
    }
    return false;
}

std::expected<void, error::Error> write_link(const project::Project& proj, const Target& target,
                                             std::string_view item) {
    if (std::ranges::contains(linked_items(target), item)) {
        ui::skipped(std::format("{} already links {}", target.name, item));
        return {};
    }
    return scaffold::ensure_line(proj.root, target.cmake, link_line(target, item));
}

std::expected<void, error::Error> link_lib(const project::Project& proj,
                                           std::span<const Target> targets, const Target& target,
                                           const Target& lib) {
    if (lib.kind != "lib") {
        return std::unexpected(error::Error(
            std::format("\"{}\" is not a lib ({}): only a lib can be depended on", lib.name, lib.kind)));
    }
    if (reaches(targets, lib, target.name)) {
        return std::unexpected(error::Error(
            target.name == lib.name
                ? std::format("\"{}\" cannot depend on itself", lib.name)
                : std::format("\"{0}\" already depends on \"{1}\": linking \"{1}\" to it would "
                              "make a cycle",
                              lib.name, target.name)));
    }
    if (auto linked = write_link(proj, target, lib.name); !linked.has_value()) {
        return linked;
    }
    const std::filesystem::path dir = lib.cmake.parent_path();
    if (std::filesystem::exists(dir / (lib.name + ".cppm"))) {
        ui::next(std::format("import {};", scaffold::path_to_module(proj.src().string(), dir.string())));
    } else if (std::filesystem::exists(dir / (lib.name + ".hpp"))) {
        ui::next(std::format("#include \"{}.hpp\"", lib.name));
    }
    return {};
}

std::expected<void, error::Error> link_third_party(const project::Project& proj,
                                                   const Target& target, std::string_view item) {
    if (auto shared = share_found_packages(proj); !shared.has_value()) {
        return shared;
    }
    return write_link(proj, target, item);
}

std::expected<Target, error::Error> pick_target(std::span<const Target> targets) {
    if (targets.empty()) {
        return std::unexpected(error::Error("no app, lib or test to wire — `cup add` one first"));
    }
    std::vector<std::string> labels;
    for (const auto& t : targets) {
        labels.push_back(std::format("{}  ({})", t.name, t.kind));
    }
    return ui::select_one("which target?", labels, labels.front())
        .and_then([targets](const std::string& picked) {
            return require_target(targets, picked.substr(0, picked.find("  (")));
        });
}

// pick_link asks what target should depend on, and for a third-party
// dependency which of its CMake targets, then wires it.
std::expected<void, error::Error> pick_link(const project::Project& proj,
                                            std::span<const Target> targets,
                                            const Target& target) {
    std::vector<std::string> labels;
    for (const auto& t : targets) {
        if (t.kind == "lib" && t.name != target.name) {
            labels.push_back(std::format("{}  (lib)", t.name));
        }
    }
    for (const auto& dep : discover_dependencies(proj)) {
        labels.push_back(std::format("{}  ({})", dep.name, dep.method));
    }
    if (labels.empty()) {
        return std::unexpected(error::Error(
            std::format("nothing \"{}\" could depend on — `cup add lib` or `cup register` first",
                        target.name)));
    }
    const auto picked = ui::select_one(std::format("what does '{}' depend on?", target.name), labels,
                                       labels.front());
    if (!picked.has_value()) {
        return std::unexpected(picked.error());
    }
    const std::string name = picked->substr(0, picked->find("  ("));
    if (picked->ends_with("  (lib)")) {
        return link_target(proj, target.name, name);
    }
    const auto item = ui::text("CMake target?", third_party_item(proj, name).value_or(name),
                               scaffold::validate_non_empty);
    if (!item.has_value()) {
        return std::unexpected(item.error());
    }
    return link_third_party(proj, target, *item);
}

std::expected<void, error::Error> pick_unlink(const project::Project& proj, const Target& target) {
    const auto items = linked_items(target);
    if (items.empty()) {
        ui::accent(std::format("{} links nothing — nothing to remove.", target.name));
        return {};
    }
    const auto picked = ui::select_one(std::format("what should '{}' stop linking?", target.name),
                                       items, items.front());
    if (!picked.has_value()) {
        return std::unexpected(picked.error());
    }
    return unlink_target(proj, target.name, *picked);
}

// make_has_nothing_to_wire tells a Make project's user why there is no line
// to write.
void make_has_nothing_to_wire() {
    ui::accent("nothing to wire: with Make, every app, lib and test already sees every lib.");
    ui::next("a third-party library's linker flags go in CUP_TP_LIBS (third_party/third_party.mk)");
}

using Pick = std::expected<void, error::Error> (*)(const project::Project&, std::span<const Target>,
                                                   const Target&);
using Apply = std::expected<void, error::Error> (*)(const project::Project&, std::string_view,
                                                    std::string_view);

// run_wiring is what link and unlink share: find the project and the target,
// then apply to every dependency named, or let pick ask for one.
std::expected<void, error::Error> run_wiring(std::span<const std::string> args, Pick pick,
                                             Apply apply) {
    const auto proj = project::find();
    if (!proj.has_value()) {
        return std::unexpected(proj.error());
    }
    if (proj->uses_make()) {
        make_has_nothing_to_wire();
        return {};
    }
    const auto targets = discover_targets(*proj);
    const auto target = args.empty() ? pick_target(targets) : require_target(targets, args[0]);
    if (!target.has_value()) {
        return std::unexpected(target.error());
    }
    if (args.size() < 2) {
        return pick(*proj, targets, *target);
    }
    for (const auto& dep : args.subspan(1)) {
        if (auto done = apply(*proj, target->name, dep); !done.has_value()) {
            return done;
        }
    }
    return {};
}

}  // namespace

std::vector<Target> discover_targets(const project::Project& proj) {
    static const std::regex kDeclaration(
        R"(\badd_(library|executable)\s*\(\s*([A-Za-z0-9_.+-]+)(?=[\s)])(?:\s+([A-Z]+)\b)?)",
        std::regex::icase);
    std::vector<Target> targets;
    std::error_code ec;
    for (std::filesystem::recursive_directory_iterator it(proj.src(), ec), end; !ec && it != end;
         it.increment(ec)) {
        if (it->path().filename() != "CMakeLists.txt") {
            continue;
        }
        const std::string code = read_code(it->path());
        const bool in_tests =
            *it->path().lexically_relative(proj.src()).begin() == std::filesystem::path("tests");
        for (std::sregex_iterator m(code.begin(), code.end(), kDeclaration), last; m != last; ++m) {
            const std::string type = (*m)[3].str();
            if (type == "ALIAS" || type == "IMPORTED") {
                continue;
            }
            const bool library = (*m)[1].str().starts_with('l') || (*m)[1].str().starts_with('L');
            const std::string_view executable_kind = in_tests ? "test" : "app";
            targets.push_back(Target{.name = (*m)[2].str(),
                                     .kind = std::string(library ? "lib" : executable_kind),
                                     .interface = library && type == "INTERFACE",
                                     .cmake = it->path()});
        }
    }
    std::ranges::sort(targets, {}, &Target::name);
    return targets;
}

std::vector<std::string> linked_items(const Target& target) {
    std::vector<std::string> items;
    for (const auto& call : link_calls(read_code(target.cmake), target.name)) {
        std::ranges::copy_if(call, std::back_inserter(items),
                             [](const std::string& word) { return !is_scope(word); });
    }
    return items;
}

std::expected<void, error::Error> link_target(const project::Project& proj, std::string_view target,
                                              std::string_view dep) {
    const auto targets = discover_targets(proj);
    const auto from = require_target(targets, target);
    if (!from.has_value()) {
        return std::unexpected(from.error());
    }
    if (const Target* lib = find_target(targets, dep); lib != nullptr) {
        return link_lib(proj, targets, *from, *lib);
    }
    if (dep.contains("::")) {
        return link_third_party(proj, *from, dep);
    }
    if (const auto item = third_party_item(proj, dep); item.has_value()) {
        if (auto linked = link_third_party(proj, *from, *item); !linked.has_value()) {
            return linked;
        }
        ui::next(std::format("if {} names its CMake target differently: cup unlink {} {}, then "
                             "cup link {} <its::target>",
                             dep, target, dep, target));
        return {};
    }
    std::vector<std::string> known;
    for (const auto& t : targets) {
        if (t.kind == "lib") {
            known.push_back(t.name);
        }
    }
    std::ranges::transform(discover_dependencies(proj), std::back_inserter(known),
                           &Dependency::name);
    return std::unexpected(error::Error(
        std::format("no lib or registered dependency named \"{}\". Known: {}", dep,
                    join_names(known))));
}

std::expected<void, error::Error> unlink_target(const project::Project& proj,
                                                std::string_view target, std::string_view dep) {
    const auto from = require_target(discover_targets(proj), target);
    if (!from.has_value()) {
        return std::unexpected(from.error());
    }
    const auto items = linked_items(*from);
    std::string item(dep);
    if (!std::ranges::contains(items, item)) {
        item = third_party_item(proj, dep).value_or(item);
    }
    if (!std::ranges::contains(items, item)) {
        return std::unexpected(error::Error(
            std::format("\"{}\" does not link \"{}\". It links: {}", target, dep, join_names(items))));
    }
    const auto lines = own_lines(*from, [&item](const std::string& word) { return word == item; });
    if (lines.empty()) {
        return std::unexpected(error::Error(
            std::format("{} links {} along with other libraries in one call — edit it by hand",
                        scaffold::rel(proj.root, from->cmake), item)));
    }
    return remove_lines(proj, *from, lines);
}

std::expected<void, error::Error> unlink_third_party(const project::Project& proj,
                                                     std::string_view name) {
    const std::string prefix = std::string(name) + "::";
    for (const auto& target : discover_targets(proj)) {
        const auto lines = own_lines(target, [name, &prefix](const std::string& word) {
            return word == name || word.starts_with(prefix);
        });
        if (auto removed = remove_lines(proj, target, lines); !removed.has_value()) {
            return removed;
        }
    }
    return {};
}

std::expected<void, error::Error> run_link(std::span<const std::string> args) {
    return run_wiring(args, &pick_link, &link_target);
}

std::expected<void, error::Error> run_unlink(std::span<const std::string> args) {
    return run_wiring(
        args,
        [](const project::Project& proj, std::span<const Target>, const Target& target) {
            return pick_unlink(proj, target);
        },
        &unlink_target);
}

}
