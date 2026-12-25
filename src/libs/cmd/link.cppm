module;
#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>
export module cmd:link;

export import error;
export import project;

// Declarations only, defined in Link.cpp. `cup link` wires one of the
// project's own targets (an app, a lib or a test) to what it depends on —
// another lib, or a third-party dependency registered with `cup register` —
// by writing a target_link_libraries line next to the target's declaration;
// `cup unlink` takes such a line out again.
export namespace cmd {

// Target is one CMake target declared under src/.
struct Target {
    std::string name;
    std::string kind;             // "app", "lib" or "test"
    bool interface = false;       // add_library(<name> INTERFACE): a header-only lib
    std::filesystem::path cmake;  // the CMakeLists.txt declaring it
};

// discover_targets lists the targets every CMakeLists.txt under src/ declares
// with a literal name, sorted by name. ALIAS and IMPORTED ones are not the
// project's own to wire, so they are left out.
[[nodiscard]] std::vector<Target> discover_targets(const project::Project& proj);

// linked_items returns what target's CMakeLists.txt links it to, in order:
// every item of its target_link_libraries calls, scope keywords left out.
[[nodiscard]] std::vector<std::string> linked_items(const Target& target);

// link_target wires target to dep, which is the name of a lib, the name of a
// registered third-party dependency, or an explicit CMake target
// (`GTest::gtest_main`). Already wired is a no-op; a dependency between libs
// that would close a cycle is an error.
[[nodiscard]] std::expected<void, error::Error> link_target(const project::Project& proj,
                                                            std::string_view target,
                                                            std::string_view dep);

// unlink_target removes the line link_target wrote.
[[nodiscard]] std::expected<void, error::Error> unlink_target(const project::Project& proj,
                                                              std::string_view target,
                                                              std::string_view dep);

// unlink_third_party removes every line wiring a target to the third-party
// dependency name (or to one of its name::* targets): `cup unregister` calls
// it so no target is left linking a dependency that is gone.
[[nodiscard]] std::expected<void, error::Error> unlink_third_party(const project::Project& proj,
                                                                   std::string_view name);

// run_link is `cup link [target] [dep...]`, run_unlink `cup unlink [target]
// [dep...]`; both prompt for what is missing.
[[nodiscard]] std::expected<void, error::Error> run_link(std::span<const std::string> args);
[[nodiscard]] std::expected<void, error::Error> run_unlink(std::span<const std::string> args);

}
