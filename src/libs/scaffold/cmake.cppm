module;
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
export module scaffold:cmake;

export import error;

// Declarations only, same reasoning as render.cppm: the definitions (in
// Cmake.cpp) import ui and use <regex>/<fstream> internally. Unlike the
// earlier design, <filesystem> here turned out to be safe alongside
// render.cppm's and compiler.cppm's own <filesystem> — the project
// :config/:io BMI-merge failure (constraint 1) does not reproduce for three
// interface partitions all reaching <filesystem> in this module; verified by
// building on GCC 14 before this changed from plain std::string paths.
export namespace scaffold {

// read_file_lines exposes a file's lines to callers outside this module (e.g.
// a future dependency scanner). nullopt only if the file could not be read.
[[nodiscard]] std::optional<std::vector<std::string>> read_file_lines(const std::filesystem::path& path);

// remove_dir deletes a directory tree, ignoring a missing path.
void remove_dir(const std::filesystem::path& path);

// ensure_line appends line to a CMakeLists (creating it if absent) unless
// already present, verbatim.
[[nodiscard]] std::expected<void, error::Error> ensure_line(const std::filesystem::path& root,
                                                             const std::filesystem::path& path,
                                                             std::string_view line);

// ensure_line_before inserts line immediately before the first line equal to
// anchor, keeping ordering-sensitive directives correct (e.g. third_party must
// precede src/libs). Falls back to appending if the anchor is absent.
[[nodiscard]] std::expected<void, error::Error> ensure_line_before(const std::filesystem::path& root,
                                                                   const std::filesystem::path& path,
                                                                   std::string_view line,
                                                                   std::string_view anchor);

// remove_line deletes every occurrence of the exact line. Returns true if any
// was removed.
[[nodiscard]] std::expected<bool, error::Error> remove_line(const std::filesystem::path& root,
                                                             const std::filesystem::path& path,
                                                             std::string_view line);

// remove_matching_line deletes every line whose trimmed text matches the
// ECMAScript regex pattern at its start. Used where the registered line may
// carry extra arguments.
[[nodiscard]] std::expected<bool, error::Error> remove_matching_line(const std::filesystem::path& root,
                                                                      const std::filesystem::path& path,
                                                                      std::string_view pattern);

// append_block appends a multi-line block unless marker already appears in the
// file, treating a repeat registration as a no-op.
[[nodiscard]] std::expected<void, error::Error> append_block(const std::filesystem::path& root,
                                                              const std::filesystem::path& path,
                                                              std::string_view marker,
                                                              std::string_view block);

// remove_fetch_content_block removes the FetchContent_Declare(name …) …
// FetchContent_MakeAvailable(name) block, the inverse of a cmake-download
// registration. Returns true if a block was removed.
[[nodiscard]] std::expected<bool, error::Error> remove_fetch_content_block(
    const std::filesystem::path& root, const std::filesystem::path& path, std::string_view name);

// add_module_source appends filename to a library's FILE_SET CXX_MODULES
// FILES block, matching the indentation of the first entry. Idempotent.
[[nodiscard]] std::expected<void, error::Error> add_module_source(const std::filesystem::path& root,
                                                                   const std::filesystem::path& path,
                                                                   std::string_view filename);

// add_header_source appends filename to a header library's FILE_SET HEADERS
// FILES block, matching the indentation of the first entry. Idempotent. It is
// the header-family analogue of add_module_source.
[[nodiscard]] std::expected<void, error::Error> add_header_source(const std::filesystem::path& root,
                                                                   const std::filesystem::path& path,
                                                                   std::string_view filename);

// ensure_header_lib_compiled promotes a header library's CMakeLists from an
// INTERFACE library to a compiled one so it can build a .cpp source. A
// header-only lib is declared `add_library(<name> INTERFACE)` with
// INTERFACE-scoped properties; adding the first compiled component turns it
// into `add_library(<name>)`, static or shared as BUILD_SHARED_LIBS says, with
// those properties rescoped to PUBLIC. A no-op if the lib is already compiled.
[[nodiscard]] std::expected<void, error::Error> ensure_header_lib_compiled(const std::filesystem::path& root,
                                                                         const std::filesystem::path& path,
                                                                         std::string_view name);

// add_partition_import re-exports a module partition from its lib's primary
// module interface unit, inserting `export import :<partition>;` — appended
// to the existing block of partition imports, or as a fresh block right after
// the `export module` declaration. Idempotent.
[[nodiscard]] std::expected<void, error::Error> add_partition_import(const std::filesystem::path& root,
                                                                      const std::filesystem::path& primary,
                                                                      std::string_view partition);

// list_subdirs returns the sorted names of immediate subdirectories of path.
[[nodiscard]] std::vector<std::string> list_subdirs(const std::filesystem::path& path);

}
